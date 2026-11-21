#!/usr/bin/env python3
"""The TIM/AVPC V9938 Graphics Demo, replayed over the host bus.

Gary Bowser's 1988 TI-99/4A cartridge (JS99'er ships it as gdemo8.bin) reaches the
VDP only through its ports. Every command goes the same way: poll CE through S#15=2,
point R#17 at R#36, stream DX, DY, NX, NY, CLR, ARG and CMD through port 3. This
stage sends that traffic section by section, with the cartridge's coordinates, its
loop structure and its random number generator, and checks VRAM and the picture at
each of the cartridge's pauses against a model of HMMV, LINE and PSET written from
the data book and openMSX.

What differs from the cartridge:
  - the title and interlude pages draw their text in sprites from the console's
    GROM font, which this rig does not have; the pages are set up and left blank
  - the cartridge's pauses keep calling the generator while they wait, so its random
    sections never repeat; here the seed is fixed and the pauses leave it alone
  - the string-art finale is not replayed
  - loop counts are scaled down unless LIVE9918_GDEMO_FULL is set; the whole demo
    takes many minutes over the probe

The model works in logical VRAM, 256 bytes a line, as G6 and G7 address it; the
board stores G6/G7 planar, so VRAM is compared after the same remap.
"""

import os
import time

import probe as probe_module
import v9938

DIX, DIY, MAJ = 0x04, 0x08, 0x01
HMMV, LINE, PSET = 0xC0, 0x70, 0x50
MODE_R0R1 = {6: (0x0A, 0x63), 7: (0x0E, 0x63)}

# a85e: the colour bars - x1, y1, x2, y2, colour
BARS = [(0x000, 0x00, 0x039, 0xAB, 0xFF), (0x03A, 0x00, 0x08F, 0xAB, 0xBB), (0x090, 0x00, 0x0E0, 0xAB, 0xEE),
        (0x0E1, 0x00, 0x131, 0xAB, 0x22), (0x132, 0x00, 0x17F, 0xAB, 0xDD), (0x180, 0x00, 0x1CB, 0xAB, 0x88),
        (0x1CC, 0x00, 0x1FF, 0xAB, 0x55), (0x000, 0xAC, 0x04D, 0xD3, 0x44), (0x0AC, 0xD3, 0x04E, 0xAC, 0xFF),
        (0x0AD, 0xAC, 0x10C, 0xD3, 0x55)]


def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


class Model:
    """HMMV, LINE and PSET with logical operation IMP, per the data book and openMSX."""

    def __init__(self):
        self.vram = bytearray(0x20000)
        self.set_mode(6)

    def set_mode(self, mode):
        self.shift = 1 if mode == 6 else 0
        self.width = 512 if mode == 6 else 256

    def pset(self, x, y, clr):
        x &= self.width - 1
        a = (y & 511) * 256 + (x >> self.shift)
        if self.shift:
            sh = 0 if x & 1 else 4
            self.vram[a] = (self.vram[a] & ~(0x0F << sh) & 0xFF) | ((clr & 0x0F) << sh)
        else:
            self.vram[a] = clr & 0xFF

    def hmmv(self, dx, dy, nx, ny, clr, arg):
        bpl = self.width >> self.shift
        dxb = (dx & 511) >> self.shift
        if dxb >= bpl:
            n = 1
        else:
            n = ((nx & 1023) >> self.shift) or bpl
            n = min(n, dxb + 1) if arg & DIX else min(n, bpl - dxb)
        rows = (ny & 1023) or 1024
        dy &= 1023
        if arg & DIY:
            rows = min(rows, dy + 1)
        tx, ty = (-1 if arg & DIX else 1), (-1 if arg & DIY else 1)
        for j in range(rows):
            base = ((dy + ty * j) & 511) * 256
            for i in range(n):
                self.vram[base + ((dxb + tx * i) & (bpl - 1))] = clr

    def line(self, dx, dy, nx, ny, clr, arg):
        nx &= 1023
        ny &= 1023
        dy &= 1023
        adx = dx & 511
        asx = ((nx - 1) & 0xFFFFFFFF) >> 1
        anx = 0
        tx, ty = (-1 if arg & DIX else 1), (-1 if arg & DIY else 1)
        while True:
            self.pset(adx, dy, clr)
            if not arg & MAJ:
                adx += tx
                if anx == nx or adx & self.width:
                    return
                anx += 1
                if asx < ny:
                    asx += nx
                    dy += ty
                    if ty < 0 and dy < 0:
                        return
                asx = (asx - ny) & 1023
            else:
                dy += ty
                if ty < 0 and dy < 0:
                    return
                if asx < ny:
                    asx += nx
                    adx += tx
                asx = (asx - ny) & 1023
                if anx == nx or adx & self.width:
                    return
                anx += 1

    def physical(self):
        out = bytearray(0x20000)
        out[0:0x10000] = self.vram[0::2]
        out[0x10000:] = self.vram[1::2]
        return bytes(out)

    def frame(self, rows, r2, r23=0):
        out = bytearray()
        for y in range(rows):
            line = ((r2 << 3) | 7) & (0x100 | ((y + r23) & 0xFF))
            out += self.vram[line * 256:line * 256 + 256]
        return bytes(out)


class Demo:
    def __init__(self, t, p, check, full):
        self.t, self.p, self.check, self.full = t, p, check, full
        self.model = Model()
        self.seed = 0x5A3C
        self.ws = [0] * 16
        self.r2, self.rows = 0x1F, 212
        self.issued = 0

    def scaled(self, n, small):
        return n if self.full else small

    def rand(self):
        self.seed = (self.seed * 0x6FE5 + 0x7AB9) & 0xFFFF
        return self.seed

    def reg(self, r, v):
        self.p.write_port(1, bytes((v & 0xFF, 0x80 | r)))

    def wait_ce(self):
        self.reg(15, 2)
        deadline = time.time() + 2
        while self.p.read_port(1, 1)[0] & 0x01:
            if time.time() > deadline:
                self.check("CE clears", False, "stuck after %d commands" % self.issued)
                break
        self.reg(15, 0)

    def command(self, dx, dy, nx, ny, clr, arg, op):
        """ac54: wait for CE, then R#17 = 36 and the seven parameters through port 3."""
        self.wait_ce()
        self.reg(17, 0x24)
        words = [dx, dy, nx, ny]
        self.p.write_port(3, bytes(b for w in words for b in (w & 0xFF, (w >> 8) & 0xFF)) +
                          bytes((clr & 0xFF, arg & 0xFF, op)))
        self.issued += 1
        getattr(self.model, {HMMV: "hmmv", LINE: "line", PSET: "pset"}[op])(
            *((dx, dy, clr) if op == PSET else (dx, dy, nx, ny, clr & 0xFF, arg)))

    def box(self, x1, y1, x2, y2, c):
        """aa3e: a filled rectangle between two corners; a zero span sends NX or NY as 0."""
        arg = 0
        d = s16(x2 - x1)
        nx = 0
        if d:
            arg |= DIX if d < 0 else 0
            nx = abs(d) + 1
        d = s16(y2 - y1)
        ny = 0
        if d:
            arg |= DIY if d < 0 else 0
            ny = abs(d) + 1
        self.ws[6:9] = [nx, ny, arg]
        self.command(x1, y1, nx, ny, c, arg, HMMV)

    def line(self, x1, y1, x2, y2, c):
        """aa78: the end point is incremented before the spans are taken, as the cartridge does."""
        arg = 0
        dx = s16(x2 + 1 - x1)
        dy = s16(y2 + 1 - y1)
        arg |= DIX if dx <= 0 else 0
        arg |= DIY if dy <= 0 else 0
        nx, ny = abs(dx), abs(dy)
        if not nx > ny:
            arg |= MAJ
            nx, ny = ny, nx
        self.ws[6:9] = [nx, ny, arg]
        self.command(x1, y1, nx, ny, c, arg, LINE)

    def dot(self, x, y, c):
        """aa26: PSET sends whatever NX, NY and ARG the last box or line left in the workspace."""
        self.command(x, y, self.ws[6], self.ws[7], c, self.ws[8], PSET)

    def screen(self, mode, r1):
        """a740: R#0-R#2 through port 3 from R#17 = 0, R#9, blank, clear one page, unblank."""
        self.wait_ce()
        self.reg(17, 0x00)
        self.p.write_port(3, bytes(MODE_R0R1[mode] + (r1 >> 8,)))
        self.reg(9, r1 & 0xFF)
        self.model.set_mode(mode)
        self.r2, self.rows = r1 >> 8, 212 if r1 & 0x80 else 192
        self.reg(1, 0x03)
        y0 = (r1 >> 13) << 8
        self.box(0, y0, 0x1FF if mode == 6 else 0xFF, y0 + 0xD3, 0)
        self.wait_ce()
        self.reg(1, 0x63)

    def bounce(self, v, step, limits):
        """a780: each value walks by its step and turns back when it passes its limit, compared unsigned."""
        for k in range(4):
            while True:
                v[k] = (v[k] + step[k]) & 0xFFFF
                if v[k] <= limits[k]:
                    break
                step[k] = (-step[k]) & 0xFFFF

    def pause(self, name, either=False):
        """a700 waits for the frame counter; here it is where VRAM and the picture are checked."""
        self.wait_ce()
        self.t.wait_frames(3)
        got = self.t.read(self.t.vdp, 0x20000)
        want = self.model.physical()
        bad = sum(1 for a, b in zip(got, want) if a != b)
        self.check("%s: VRAM" % name, bad == 0, "%d bytes differ after %d commands" % (bad, self.issued))
        page0 = self.model.frame(self.rows, self.r2 & ~0x20)
        page1 = self.model.frame(self.rows, self.r2 | 0x20)
        expect = page1 if self.r2 & 0x20 and not either else page0
        rows, data = self.t.capture(expect=expect)
        w = self.t.width
        if either:
            bad = [y for y in range(min(rows, self.rows)) if data[y * w:(y + 1) * w] not in
                   (page0[y * 256:(y + 1) * 256], page1[y * 256:(y + 1) * 256])]
        else:
            bad = [y for y in range(min(rows, self.rows)) if data[y * w:(y + 1) * w] != expect[y * 256:(y + 1) * 256]]
        self.check("%s: picture" % name, rows == self.rows and not bad and not self.t.dropped,
                   "rows %d bad %s" % (rows, bad[:4]))

    def interlude(self):
        """a814: the section title page, drawn in sprites the rig cannot make."""
        self.screen(6, 0x1F00)
        self.wait_ce()

    def title(self):
        self.screen(6, 0x1F80)
        for b in BARS:
            self.box(*b)
        self.pause("title bars")
        for _ in range(self.scaled(1000, 4)):
            seq = list(range(7, -1, -1)) + list(range(15, 7, -1)) + list(range(8, 16)) + list(range(0, 8))
            self.p.write_port(1, bytes(b for v in seq for b in (v, 0x80 | 18)))
        for r, v in ((8, 0x0A), (11, 0), (6, 0), (5, 0)):
            self.reg(r, v)

    def boxes(self):
        for mode, xmax in ((7, 0xFF), (6, 0x1FF)):
            self.screen(mode, 0x1F80)
            v, step, c = [0x0A, 0x96, 0x64, 0x0A], [1, 1, 1, 1], 0
            for _ in range(self.scaled(0x400, 96)):
                self.box(v[0], v[1], v[2], v[3], c)
                c += 1
                self.bounce(v, step, (xmax, 0xD3, xmax, 0xD3))
            self.pause("bouncing boxes G%d" % mode)

    def random_boxes(self):
        self.screen(6, 0x1F80)
        n = self.scaled(0x3000, 192)
        scroll = 0
        for k in range(n, 0, -1):
            self.wait_ce()
            if k <= n // 2:
                self.reg(23, scroll & 0xFF)
                scroll = (scroll & 0xFF) + 1
            self.reg(17, 0x24)
            dx, dy = self.rand() & 0x1FF, self.rand() & 0xFF
            nx, ny = (self.rand() & 0x3F) + 8, (self.rand() & 0x3F) + 8
            c = (self.rand() & 0x0F) * 0x11
            self.p.write_port(3, bytes((dx & 0xFF, dx >> 8, dy, 0, nx, 0, ny, 0, c, 0x00, HMMV)))
            self.issued += 1
            self.model.hmmv(dx, dy, nx, ny, c, 0)
        self.reg(23, 0)
        self.pause("random boxes with R#23 scrolling")

    def fans(self):
        for mode, xmax in ((7, 0xFF), (6, 0x1FF)):
            self.screen(mode, 0x1F80)
            c = 0
            for y in range(0xD4):
                self.line(0, y, 2 * y, 0xD3, c)
                c += 1
            for y in range(0xD4):
                self.line(xmax, y, (xmax - 2 * y) & 0xFFFF, 0xD3, c)
                c += 1
            x, y = xmax, 0xD3
            while y:
                self.line(x, 0, xmax, y, c)
                x, y, c = (x - 2) & 0xFFFF, y - 1, c + 1
            x, y = 0, 0xD3
            while y:
                self.line(x, 0, 0, y, c)
                x, y, c = x + 2, y - 1, c + 1
            self.pause("line fans G%d" % mode)

    def bouncing_lines(self):
        for mode, xmax, s in ((7, 0xFF, 1), (6, 0x1FF, 2)):
            self.screen(mode, 0x1F80)
            v, step, c = [0x0A, 0x96, 0x64, 0x0A], [s, s, s, s], 0
            for _ in range(self.scaled(0x1000, 128)):
                self.line(v[0], v[1], v[2], v[3], c)
                c += 1
                self.bounce(v, step, (xmax, 0xD3, xmax, 0xD3))
            self.pause("bouncing lines G%d" % mode)

    def blink(self):
        """a34e: bars on page 0, rotating squares on page 1, R#13 from 2.5 s down, then R#9 EO."""
        self.interlude()
        self.screen(7, 0x3F00)
        for b in BARS:
            self.box(*b)
        rates = [0xFF - 0x11 * k for k in range(15)] + [0x400] * 3
        if not self.full:
            rates = [0x11, 0x400]
        c = 0
        for rate in rates:
            self.reg(9, rate >> 8)
            self.reg(13, rate & 0xFF)
            for _ in range(self.scaled(7, 1)):
                r5, r6, r7, r8 = 0x100, 0x1F, 0x1BF, 0xDF
                while r5 != 0x1C0:
                    self.line(0x1F, r5, r6, 0x1BF, c)
                    self.line(r6, 0x1BF, 0xDF, r7, c)
                    self.line(0xDF, r7, r8, 0x100, c)
                    self.line(r8, 0x100, 0x1F, r5, c)
                    c, r5, r6, r7, r8 = c + 1, r5 + 1, r6 + 1, r7 - 1, r8 - 1
            self.pause("blink R#9=%02X R#13=%02X" % (rate >> 8, rate & 0xFF), either=True)
        self.reg(9, 0)
        self.reg(13, 0)

    def dots(self):
        self.interlude()
        self.screen(6, 0x1F80)
        v, step = [self.rand() & 0x1FF, 0, 0, 0], [1, 1, 0, 0]
        v[1] = self.rand() & 0xFF
        while v[1] > 0xD3:
            v[1] = self.rand() & 0xFF
        for _ in range(self.scaled(0x2000, 384)):
            self.dot(v[0], v[1], 0x0F)
            self.bounce(v, step, (0x1FF, 0xD3, 0x1FF, 0xD3))
        self.pause("random walk of dots")

        self.screen(6, 0x1F80)
        v = [self.rand() & 0x1FF, 0, 0, 0]
        v[1] = self.rand() & 0xFF
        while v[1] > 0xD3:
            v[1] = self.rand() & 0xFF
        step = [1, 1, 0, 0]
        for _ in range(self.scaled(0x40, 6)):
            for _ in range(self.rand() & 0xFF):
                self.dot(v[0], v[1], 0x0F)
                self.bounce(v, step, (0x1FF, 0xD3, 0x1FF, 0xD3))
            while True:
                sx = self.rand() >> 14
                if not sx:
                    continue
                sy = self.rand() >> 14
                if sy:
                    break
            step[0], step[1] = (sx - 2) & 0xFFFF, (sy - 2) & 0xFFFF
        self.pause("dots changing direction")

        for y in range(0xD3, self.scaled(-1, 0xD3 - 3), -1):
            for x in range(0x1FF, -1, -1):
                self.dot(x, y, self.rand() >> 12)
        self.pause("random fill")


def run(t, cdc=None):
    if "v9938" not in t.off:
        return {"ok": True, "skipped": True, "failures": [], "notes": []}

    check = v9938.Checks()
    full = bool(os.environ.get("LIVE9918_GDEMO_FULL"))
    started = time.time()
    with v9938.selected(t):
        with probe_module.opened(probe_module.spec(cdc)) as p:
            t.write(t.vdp, bytes(0x20000))
            demo = Demo(t, p, check, full)
            reg = demo.reg
            reg(1, 0)
            for r, v in ((7, 0), (8, 0x0A), (13, 0), (14, 0), (15, 0), (18, 0), (23, 0), (45, 0)):
                reg(r, v)
            demo.title()
            demo.interlude()
            demo.screen(6, 0x1F80)
            for b in BARS:
                demo.box(*b)
            demo.pause("bars")
            demo.boxes()
            demo.random_boxes()
            demo.interlude()
            demo.fans()
            demo.bouncing_lines()
            demo.blink()
            demo.dots()
            reg(1, 0)
            for i in (0, 2, 9, 13, 18, 23):
                reg(i, 0)
    notes = ["%d commands in %.0f s%s" % (demo.issued, time.time() - started, "" if full else
                                            " (scaled; LIVE9918_GDEMO_FULL=1 for the whole demo)")]
    return {"ok": not check.failures, "failures": check.failures, "notes": notes}
