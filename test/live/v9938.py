#!/usr/bin/env python3
"""The V9938 base, driven through the host bus and checked over SWD.

Runs on a build with the V9938 base and skips itself on any other. It selects the
base for its own duration and puts the TMS9918A base back afterwards, so it leaves
VRAM and the register file as `hostbus` does: destroyed, for the next stage to set.

Expected values come from the V9938 data book and openMSX, never from this firmware.
"""

import contextlib
import math
import os
import struct
import time

import probe as probe_module

CONF_VDP_BASE = 15
CONF_MDE1_MODE = 21
MDE1_ACTIVE_HIGH = 1
CONF_CAPS = 205


class Checks:
    def __init__(self):
        self.failures = []

    def __call__(self, name, ok, detail=""):
        if not ok:
            self.failures.append("%s %s" % (name, detail))


def planar(a):
    return ((a << 16) | (a >> 1)) & 0x1FFFF


def pattern(a):
    return (a * 7 + (a >> 8) * 13 + (a >> 16) * 3) & 0xFF


def to_planar(logical):
    phys = bytearray(0x20000)
    for a, b in enumerate(logical):
        phys[planar(a)] = b
    return bytes(phys)


LOGICAL = bytes(pattern(a) for a in range(0x20000))
PLANAR = to_planar(LOGICAL)


def bitmap_row(mode, vy, r2, r7, tp):
    """One captured line of G4-G7, per openMSX's line address and colour 0 rules."""
    bg = 0 if tp else (r7 & 0x0F)
    out = bytearray(256)
    if mode in ("G4", "G5"):
        line = (((r2 << 3) | 7) & (0x300 | vy)) << 7
        for i, b in enumerate(LOGICAL[line:line + 128]):
            for k, n in enumerate((b >> 4, b & 15)):
                if mode == "G4":
                    out[2 * i + k] = n or bg
                else:
                    out[2 * i + k] = (((n >> 2) or (bg >> 2) & 3) << 4) | ((n & 3) or bg & 3)
    else:
        line = (((r2 << 3) | 7) & (0x100 | vy)) << 8
        for i, b in enumerate(LOGICAL[line:line + 256]):
            if mode == "G6":
                b |= (bg << 4) if not b & 0xF0 else 0
                b |= bg if not b & 0x0F else 0
            out[i] = b
    return bytes(out)


BITMAP_R0 = {"G4": 0x06, "G5": 0x08, "G6": 0x0A, "G7": 0x0E}
BITMAP_CASES = [("G4", 0x1F, 0x00, 0x05, 0x00, 0), ("G4", 0x1F, 0x80, 0x09, 0x00, 37),
                ("G5", 0x3F, 0x80, 0x0B, 0x20, 0), ("G6", 0x3F, 0x80, 0x03, 0x00, 200),
                ("G7", 0x3F, 0x80, 0xE3, 0x00, 5)]


def bus(t, p, reg, check):
    vram = lambda a, n=1: t.read(t.vdp + a, n)
    regs = lambda: t.read(t.at(0x6000), 64)

    for r, v in enumerate((0x00, 0x20, 0xF0, 0x0E, 0xF9, 0x86, 0xF8, 0xF7)):
        reg(r, v)
    check("TI console registers decode at TMS9918A widths", list(regs()[2:7]) == [0x00, 0x0E, 0x01, 0x06, 0x00])

    reg(1, 0x00)
    reg(0, 0x00)
    reg(14, 1)
    p.write_port(1, bytes((0x23, 0x41)))
    p.write_port(0, bytes((0xA5, 0x5A)))
    check("R#14 write lands at 0x4123", list(vram(0x4123, 2)) == [0xA5, 0x5A])
    p.write_port(1, bytes((0x23, 0x01)))
    check("read back through R#14", list(p.read_port(0, 2)) == [0xA5, 0x5A])

    reg(0, 0x06)
    reg(14, 0)
    p.write_port(1, bytes((0xFF, 0x7F)))
    p.write_port(0, bytes((0x11, 0x22)))
    check("G4 address carries past >3FFF, R#14 unchanged", vram(0x4000)[0] == 0x22 and regs()[14] == 0)

    reg(0, 0x0E)
    reg(14, 0)
    p.write_port(1, bytes((0x00, 0x40)))
    p.write_port(0, bytes((0x31, 0x32)))
    check("G7 planar writes", vram(0x00000)[0] == 0x31 and vram(0x10000)[0] == 0x32)
    reg(0, 0x00)

    reg(16, 3)
    p.write_port(2, bytes((0x72, 0x05)))
    pram = t.read(t.at(0x5000), 128)
    check("port 2 palette", struct.unpack_from(">H", pram, 6)[0] == 0x0FB4 and regs()[16] == 4)

    reg(17, 7)
    p.write_port(3, bytes((0x11, 0x27)))
    r = regs()
    check("port 3 indirect writes", r[7] == 0x11 and r[8] == 0x23 and r[17] == 9)

    reg(15, 1)
    check("S#1 ID is the V9938's", p.read_port(1, 1)[0] & 0x3E == 0)
    reg(15, 0)

    reg(45, 0x40)
    p.write_port(1, bytes((0x00, 0x40)))
    before = vram(0x0000)[0]
    p.write_port(0, bytes((before ^ 0xFF,)))
    if t.target == "rp2040":
        check("MXC without expansion RAM skips", vram(0x0000)[0] == before)
    else:
        check("MXC writes expansion RAM", vram(0x20000)[0] == before ^ 0xFF and vram(0x0000)[0] == before)
    reg(45, 0)


def bitmaps(t, reg, check):
    loaded = None
    for mode, r2, r9, r7, r8, r23 in BITMAP_CASES:
        plan = mode in ("G6", "G7")
        if loaded != plan:
            t.write(t.vdp, PLANAR if plan else LOGICAL)
            loaded = plan
        reg(1, 0x00)
        for i, v in ((0, BITMAP_R0[mode]), (2, r2), (7, r7), (8, r8 | 0x02), (9, r9), (23, r23)):
            reg(i, v)
        reg(1, 0x40)
        t.wait_frames(4)
        rows, data = t.capture()
        want = 212 if r9 & 0x80 else 192
        bad = [y for y in range(min(rows, want))
               if data[y * t.width:(y + 1) * t.width] != bitmap_row(mode, (y + r23) & 0xFF, r2, r7, r8 & 0x20)]
        check("%s R2=%02X R9=%02X R23=%d" % (mode, r2, r9, r23), rows == want and not bad and not t.dropped,
              "rows %d bad %s" % (rows, bad[:4]))


PICTURES = ("lorikeet", "swirl", "mclaren")
INTERLACED = ("rainbow_lorikeet_int",)


def picture(name):
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", name + "_sc8.bin"), "rb") as f:
        return f.read()


def fields(image):
    """An interlaced picture as G7 pages: even rows on page 0, odd rows on page 1."""
    logical = bytearray(0x20000)
    for r in range(len(image) // 256):
        a = ((r & 1) << 16) | ((r >> 1) << 8)
        logical[a:a + 256] = image[r * 256:(r + 1) * 256]
    return logical


def pictures(t, reg, check):
    """256x192 GRB332 pictures in G7, each at 192 lines and scrolled at 212."""
    for name in PICTURES:
        image = picture(name)
        t.write(t.vdp, to_planar(image))
        for r9, r23 in ((0x00, 0), (0x80, 40)):
            reg(1, 0x00)
            for i, v in ((0, 0x0E), (2, 0x1F), (7, 0x00), (8, 0x02), (9, r9), (23, r23)):
                reg(i, v)
            reg(1, 0x40)
            t.wait_frames(4)
            rows, data = t.capture()
            want = 212 if r9 & 0x80 else 192
            bad = [y for y in range(min(rows, want)) if data[y * t.width:(y + 1) * t.width]
                   != image[((y + r23) & 0xFF) * 256:][:256].ljust(256, b"\x00")]
            check("G7 %s R9=%02X R23=%d" % (name, r9, r23), rows == want and not bad and not t.dropped,
                  "rows %d bad %s" % (rows, bad[:4]))
    for name in INTERLACED:
        image = picture(name)
        t.write(t.vdp, to_planar(fields(image)))
        reg(1, 0x00)
        for i, v in ((0, 0x0E), (2, 0x3F), (7, 0x00), (8, 0x02), (9, 0x0C), (23, 0)):
            reg(i, v)
        reg(1, 0x40)
        t.wait_frames(4)
        rows, data = t.capture()
        want = len(image) // 256
        bad = [r for r in range(min(rows, want)) if data[r * t.width:(r + 1) * t.width] != image[r * 256:(r + 1) * 256]]
        check("G7 %s interlaced with EO" % name, rows == want and not bad and not t.dropped,
              "rows %d bad %s" % (rows, bad[:4]))
    reg(9, 0)


def interlace(t, reg, check):
    """IL with EO: both fields at once on a progressive output, the even field on page 0."""
    t.write(t.vdp, PLANAR)
    reg(1, 0)
    for i, v in ((0, 0x0E), (2, 0x3F), (8, 0x22), (9, 0x8C), (13, 0), (23, 0)):
        reg(i, v)
    reg(1, 0x40)
    t.wait_frames(4)
    rows, data = t.capture()
    want = lambda r: LOGICAL[((r & 1) << 16) | ((r >> 1) << 8):][:256]
    bad = [r for r in range(min(rows, 424)) if data[r * t.width:(r + 1) * t.width] != want(r)]
    check("G7 interlaced with EO", rows == 424 and not bad and not t.dropped, "rows %d bad %s" % (rows, bad[:4]))
    reg(9, 0)


def text2(t, reg, check):
    m = bytearray(LOGICAL)
    t.write(t.vdp, bytes(m))
    r = {2: 0x43, 3: 0x2F, 4: 0x22, 7: 0xF4, 10: 0x04, 12: 0x1D}
    for blink in (False, True):
        reg(1, 0)
        reg(0, 0x04)
        for i in (2, 3, 4, 7, 10, 12):
            reg(i, r[i])
        reg(9, 0x80)
        reg(23, 13)
        reg(13, 0xF1 if blink else 0)
        reg(1, 0x50)
        t.wait_frames(4)
        rows, data = t.capture()
        bad = []
        for y in range(min(rows, 212)):
            sy = (y + 13) & 0xFF
            names = ((r[2] & 0x7C) << 10) + (sy >> 3) * 80
            patt = ((r[4] & 0x3F) << 11) + (sy & 7)
            cbase = (r[10] << 14) | (r[3] << 6) | 0x3F
            want = bytearray([0x44] * 256)
            for c in range(80):
                bits = m[patt + m[names + c] * 8]
                f, b = 0xF, 0x4
                if blink and m[cbase & (~0x1FF | ((sy >> 3) * 10 + c // 8))] & (0x80 >> (c & 7)):
                    f, b = 0x1, 0xD
                for k in range(3):
                    hi = f if bits & (0x80 >> (2 * k)) else b
                    lo = f if bits & (0x40 >> (2 * k)) else b
                    want[8 + 3 * c + k] = (hi << 4) | lo
            if data[y * t.width:(y + 1) * t.width] != bytes(want):
                bad.append(y)
        check("TEXT2 wide bases%s" % (" blinking" if blink else ""), rows == 212 and not bad and not t.dropped,
              "rows %d bad %s" % (rows, bad[:4]))
    reg(13, 0)
    reg(23, 0)


G7_SPRITE = [0x00, 0x01, 0x0C, 0x0D, 0x60, 0x61, 0x6C, 0x6D, 0x9D, 0x03, 0x1C, 0x1F, 0xE0, 0xE3, 0xFC, 0xFF]

# y, x, colour byte per row, pattern rows: a CC pair, nine on one line, an early-clock sprite
SPRITES = ([(29, 40, [r % 15 + 1 for r in range(16)], [0x81, 0x42, 0x24, 0x18, 0xFF, 0x0F, 0xF0, 0xAA]),
            (29, 44, [0x42] * 16, [0xFF] * 8)] +
           [(99, 10 + 20 * i, [5 + i % 8] * 16, [0xF0] * 8) for i in range(9)] +
           [(150, 28, [0x8C] * 16, [0xFF] * 8)])


def sprite_row(y, lut):
    """Mode-2 sprites on one line, per openMSX: eight per line, lower numbers on top, a
    CC=1 run ORs into the sprite before it, EC shifts 32 left."""
    vis = []
    for sy, sx, col, rows in SPRITES:
        row = (y - 1 - sy) & 0xFF
        if row < 8 and len(vis) < 8:
            vis.append((sx - (32 if col[row] & 0x80 else 0), rows[row] << 24, col[row]))
    out = bytearray(256)
    first = next((i for i, v in enumerate(vis) if not v[2] & 0x40), len(vis))
    for i in range(len(vis) - 1, first - 1, -1):
        x0, pat, ca = vis[i]
        for k in range(32):
            x = x0 + k
            if not pat & (0x80000000 >> k) or not 0 <= x < 256:
                continue
            c = ca & 15
            for j in range(i + 1, len(vis)):
                if not vis[j][2] & 0x40:
                    break
                s = x - vis[j][0]
                if 0 <= s < 32 and vis[j][1] & (0x80000000 >> s):
                    c |= vis[j][2] & 15
            out[x] = lut[c]
    return bytes(out)


def sprites(t, p, reg, check):
    for mode, r0, r5, r11, r6, plan, lut in (("G4", 0x06, 0xEF, 0, 0x0F, False, list(range(16))),
                                             ("G7", 0x0E, 0xF7, 1, 0x1E, True, G7_SPRITE)):
        attr = ((r11 << 15) | (r5 << 7)) & ~0x1FF
        logical = bytearray(0x20000)
        for n, (sy, sx, col, rows) in enumerate(SPRITES):
            logical[attr + 4 * n:attr + 4 * n + 4] = bytes((sy, sx, n, 0))
            logical[attr - 0x200 + 16 * n:attr - 0x200 + 16 * n + 16] = bytes(col)
            logical[((r6 & 0x3F) << 11) + 8 * n:((r6 & 0x3F) << 11) + 8 * n + 8] = bytes(rows)
        logical[attr + 4 * len(SPRITES)] = 216
        t.write(t.vdp, to_planar(logical) if plan else bytes(logical))
        reg(1, 0)
        for r, v in ((0, r0), (2, 0x3F), (5, r5), (11, r11), (6, r6), (7, 0), (8, 0x20), (9, 0x80), (23, 0), (15, 0)):
            reg(r, v)
        reg(1, 0x40)
        t.wait_frames(4)
        rows, data = t.capture()
        bad = [y for y in range(min(rows, 212)) if data[y * t.width:(y + 1) * t.width] != sprite_row(y, lut)]
        s0 = 0
        p.read_port(1, 1)
        for _ in range(8):
            time.sleep(0.007)
            s0 = p.read_port(1, 1)[0] & 0x7F
            if s0 & 0x40:
                break
        check("%s sprites: CC, EC, ninth sprite" % mode, rows == 212 and not bad and not t.dropped and s0 == 0x4A,
              "bad %s S#0 %02X" % (bad[:4], s0))


def commands(t, p, reg, check):
    def status(s):
        reg(15, s)
        v = p.read_port(1, 1)[0]
        reg(15, 0)
        return v

    def run(regs32, op):
        reg(17, 32)
        p.write_port(3, bytes(regs32))
        reg(46, op)
        deadline = time.time() + 2
        while status(2) & 0x01:
            if time.time() > deadline:
                return False
        return True

    def args(sx, sy, dx, dy, nx, ny, clr=0):
        return [sx & 255, sx >> 8, sy & 255, sy >> 8, dx & 255, dx >> 8, dy & 255, dy >> 8,
                nx & 255, nx >> 8, ny & 255, ny >> 8, clr, 0]

    reg(1, 0)
    reg(0, 0x06)
    reg(2, 0x1F)
    reg(9, 0x80)
    reg(1, 0x40)
    t.write(t.vdp, bytes(0x20000))

    ok = run(args(0, 0, 10, 20, 100, 50, 0x5A), 0xC0)
    v = t.read(t.vdp, 0x10000)
    check("HMMV", ok and all(v[(20 + y) * 128 + 5 + x] == 0x5A for y in range(50) for x in range(50))
          and v[19 * 128 + 5] == 0 and v[20 * 128 + 55] == 0)

    ok = run(args(10, 20, 120, 100, 100, 50), 0xD0)
    v = t.read(t.vdp, 0x10000)
    check("HMMM", ok and all(v[(100 + y) * 128 + 60 + x] == 0x5A for y in range(50) for x in range(50)))

    ok = run(args(0, 0, 0, 180, 255, 10, 0x0C), 0x70)
    v = t.read(t.vdp, 0x10000)
    px = lambda x, y: (v[y * 128 + x // 2] >> (0 if x & 1 else 4)) & 15
    cols = sum(1 for x in range(256) if sum(px(x, y) == 0x0C for y in range(178, 194)) == 1)
    check("LINE", ok and cols == 256 and px(0, 180) == 12 and px(255, 190) == 12, "%d columns" % cols)

    ok = run(args(0, 0, 33, 7, 0, 0, 0x09), 0x50) and run(args(33, 7, 0, 0, 0, 0), 0x40)
    check("PSET and POINT", ok and status(7) == 0x09)

    reg(17, 36)
    p.write_port(3, bytes([200, 0, 150, 0, 4, 0, 2, 0, 0x11, 0]))
    reg(46, 0xF0)
    for b in (0x12, 0x34, 0x56):
        if status(2) & 0x80:
            reg(44, b)
    v = t.read(t.vdp, 0x10000)
    got = [v[150 * 128 + 100], v[150 * 128 + 101], v[151 * 128 + 100], v[151 * 128 + 101]]
    check("HMMC through R#44", got == [0x11, 0x12, 0x34, 0x56] and not status(2) & 1, str(got))


def line_flag(p, reg, check):
    reg(1, 0x40)
    reg(19, 100)
    reg(15, 1)
    seen = {}
    for ie1 in (0x00, 0x10):
        reg(0, ie1)
        p.read_port(1, 1)
        hits = 0
        for _ in range(150):
            time.sleep(0.004)
            hits += p.read_port(1, 1)[0] & 1
        seen[ie1] = hits / 150.0
    reg(0, 0)
    reg(15, 0)
    reg(19, 0)
    check("FH live with IE1 off, latched with IE1 on", seen[0x00] < 0.05 and seen[0x10] > 0.15,
          "%.2f / %.2f" % (seen[0x00], seen[0x10]))


MODEL = "f16.obj"
MODEL_COLOURS = {"MainBody_Cone": 0xB6, "Cockpit_Mesh": 0xE3}
MODEL_VIEW = (150, 35)
MAJ, DIX, DIY = 0x01, 0x04, 0x08


def model_lines():
    """The model's edges in G7 screen space as (x0, y0, x1, y1, colour), for the objects MODEL_COLOURS names."""
    verts, objects = [], []
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", MODEL)) as f:
        for line in f:
            w = line.split()
            if w and w[0] == "o":
                objects.append((w[1], {}))
            elif w and w[0] == "v":
                verts.append(tuple(map(float, w[1:4])))
            elif w and w[0] == "f":
                face = [int(v.split("/")[0]) - 1 for v in w[1:]]
                objects[-1][1].update(((min(a, b), max(a, b)), None) for a, b in zip(face, face[1:] + face[:1]))
    objects = [(name, edges) for name, edges in objects if name in MODEL_COLOURS]

    yaw, pitch = (math.radians(a) for a in MODEL_VIEW)
    turned = {}
    for i in {i for _, edges in objects for e in edges for i in e}:
        x, y, z = verts[i]
        x, z = x * math.cos(yaw) + z * math.sin(yaw), z * math.cos(yaw) - x * math.sin(yaw)
        turned[i] = (x, y * math.cos(pitch) - z * math.sin(pitch))
    xs, ys = [v[0] for v in turned.values()], [v[1] for v in turned.values()]
    scale = min(240 / (max(xs) - min(xs)), 196 / (max(ys) - min(ys)))
    cx, cy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    screen = {i: (int(128.5 + (x - cx) * scale), int(106.5 - (y - cy) * scale)) for i, (x, y) in turned.items()}

    lines = []
    for name, edges in objects:
        segments = dict.fromkeys(tuple(sorted((screen[a], screen[b]))) for a, b in edges)
        lines += [a + b + (MODEL_COLOURS[name],) for a, b in segments if a != b]
    return lines


def line_args(x0, y0, x1, y1):
    """LINE's DX, DY, NX (long side), NY (short side) and ARG for a line from (x0, y0) to (x1, y1)."""
    dx, dy = x1 - x0, y1 - y0
    arg = (DIX if dx < 0 else 0) | (DIY if dy < 0 else 0) | (MAJ if abs(dy) > abs(dx) else 0)
    return x0, y0, max(abs(dx), abs(dy)), min(abs(dx), abs(dy)), arg


def line_dots(x, y, nx, ny, arg):
    """The dots LINE sets, after openMSX's VDPCmdEngine::executeLine for an on-screen line."""
    tx, ty = (-1 if arg & DIX else 1), (-1 if arg & DIY else 1)
    asx, anx = ((nx - 1) & 0xFFFFFFFF) >> 1, 0
    while True:
        yield x, y
        if arg & MAJ:
            y += ty
            if asx < ny:
                asx += nx
                x += tx
            asx = (asx - ny) & 1023
            if anx == nx:
                return
        else:
            x += tx
            if anx == nx:
                return
            if asx < ny:
                asx += nx
                y += ty
            asx = (asx - ny) & 1023
        anx += 1


def wireframe(t, p, reg, draw_only=False):
    """The model drawn edge by edge with LINE on G7 page 0; returns the expected screen."""
    reg(1, 0)
    for r, v in ((0, 0x0E), (2, 0x1F), (7, 0), (8, 0x0A), (9, 0x80), (23, 0)):
        reg(r, v)
    t.write(t.vdp, bytes(0x20000))
    reg(1, 0x40)
    expect = bytearray(256 * 212)
    reg(15, 2)
    for x0, y0, x1, y1, colour in model_lines():
        x, y, nx, ny, arg = line_args(x0, y0, x1, y1)
        reg(17, 36)
        p.write_port(3, bytes((x, 0, y, 0, nx, 0, ny, 0, colour, arg, 0x70)))
        if not draw_only:
            for dx, dy in line_dots(x, y, nx, ny, arg):
                expect[dy * 256 + dx] = colour
        deadline = time.time() + 2
        while p.read_port(1, 1)[0] & 0x01:
            if time.time() > deadline:
                reg(15, 0)
                return None
    reg(15, 0)
    return expect


def wireframe_check(t, p, reg, check):
    start = time.time()
    expect = wireframe(t, p, reg)
    if expect is None:
        check("LINE wireframe of %s" % MODEL, False, "CE stuck")
        return
    t.wait_frames(2)
    rows, data = t.capture()
    bad = [y for y in range(212) if data[y * t.width:y * t.width + 256] != expect[y * 256:(y + 1) * 256]]
    check("LINE wireframe of %s" % MODEL, rows == 212 and not bad,
          "rows %d, %d differ from %s, %.1fs" % (rows, len(bad), bad[:4], time.time() - start))


def select(t, base):
    t.lock()
    t.conf(CONF_VDP_BASE, base)
    t.write(t.inst + t.off["configDirty"], b"\x01")
    time.sleep(0.2)


@contextlib.contextmanager
def selected(t):
    """The V9938 base for the duration, with ports 2 and 3 on, and the TMS9918A base and the saved
    MDE1 mode back afterwards."""
    mde1 = t.conf(CONF_MDE1_MODE)
    t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
    select(t, 1)
    try:
        yield
    finally:
        select(t, 0)
        t.conf(CONF_MDE1_MODE, mde1)


def unlock(t, reg, check):
    reg(1, 0)
    for i in (0, 2, 9, 23):
        reg(i, 0)
    reg(57, 0x1C)
    reg(57, 0x1C)
    check("F18A unlock under the V9938 base", t.read(t.inst + t.off["isUnlocked"], 1)[0] == 1)
    t.conf(CONF_VDP_BASE, 0)
    t.write(t.inst + t.off["configDirty"], b"\x01")
    time.sleep(0.2)
    check("an unlocked base change waits for the next boot", t.read(t.inst + t.off["vdpBase"], 1)[0] == 1)
    reg(57, 0x00)


GROUPS = (
    ("bus", "VRAM and registers through the ports, with R#14 and the indirect port",
     lambda t, p, reg, check: bus(t, p, reg, check)),
    ("bitmaps", "G4 to G7 rows against VRAM, with page select and vertical scroll",
     lambda t, p, reg, check: bitmaps(t, reg, check)),
    ("pictures", "SCREEN 8 pictures in G7: progressive, scrolled at 212 lines, and interlaced",
     lambda t, p, reg, check: pictures(t, reg, check)),
    ("interlace", "IL with EO: both fields at once, the even field on page 0",
     lambda t, p, reg, check: interlace(t, reg, check)),
    ("text2", "TEXT2 at 80 columns, with blinking", lambda t, p, reg, check: text2(t, reg, check)),
    ("sprites", "Sprite mode 2 in G4 and G7", lambda t, p, reg, check: sprites(t, p, reg, check)),
    ("commands", "HMMV, HMMM, LINE, PSET, POINT and HMMC", lambda t, p, reg, check: commands(t, p, reg, check)),
    ("wireframe", "The %s model drawn with LINE, against the openMSX LINE model" % MODEL,
     lambda t, p, reg, check: wireframe_check(t, p, reg, check)),
    ("line-flag", "FH live with IE1 off, latched with IE1 on", lambda t, p, reg, check: line_flag(p, reg, check)),
    ("unlock", "The F18A unlock under the V9938 base, and a base change made while unlocked",
     lambda t, p, reg, check: unlock(t, reg, check)),
)
SHOWS = PICTURES + INTERLACED + ("wireframe",)


def run(t, cdc=None, only=None, after=None):
    """Every group, or the ones in `only`. `after(name)` runs after each, with the V9938 base
    still selected, so a caller can capture what the group left on screen."""
    if "v9938" not in t.off:
        return {"ok": True, "skipped": True, "failures": [], "notes": []}

    check = Checks()
    with selected(t):
        check("CAPS reports the V9938", t.conf(CONF_CAPS) == 1)
        check("config selects the V9938 base", t.read(t.inst + t.off["vdpBase"], 1)[0] == 1)
        with probe_module.opened(probe_module.spec(cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            for name, _, group in GROUPS:
                if only is None or name in only:
                    group(t, p, reg, check)
                    if after:
                        after(name)

    notes = ["port 2/3 reads alias ports 0/1: the read PIO does not sample MODE1"]
    return {"ok": not check.failures, "failures": check.failures, "notes": notes}


def show(t, cdc, name, after):
    """A picture, or the wireframe, on screen in the V9938 base for `after()` to capture."""
    if "v9938" not in t.off:
        raise SystemExit("not a V9938 build")
    if name not in SHOWS:
        raise ValueError("nothing to show called %s" % name)
    with selected(t):
        with probe_module.opened(probe_module.spec(cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            if name == "wireframe":
                wireframe(t, p, reg, draw_only=True)
            else:
                il = name in INTERLACED
                reg(1, 0x00)
                for r, v in ((0, 0x0E), (7, 0x00), (8, 0x0A), (23, 0), (9, 0x0C if il else 0x00),
                             (2, 0x3F if il else 0x1F)):
                    reg(r, v)
                t.write(t.vdp, to_planar(fields(picture(name)) if il else picture(name)))
                reg(1, 0x40)
            t.wait_frames(2)
            after()


def gallery(t, reg, interval):
    """The pictures in turn, each loaded into the hidden G7 page before it is shown. An interlaced
    picture fills both pages, so the screen blanks while it, or the one after it, loads."""
    shows = [(name, False) for name in PICTURES] + [(name, True) for name in INTERLACED]
    images = [picture(name) for name, _ in shows]
    logical = bytearray(0x20000)
    reg(1, 0x00)
    for i, v in ((0, 0x0E), (7, 0x00), (8, 0x02), (23, 0)):
        reg(i, v)
    page, was_il, n = 1, False, 0
    while True:
        k = n % len(shows)
        name, il = shows[k]
        if il or was_il:
            reg(1, 0x00)
        if il:
            logical = fields(images[k])
        else:
            page ^= 1
            logical[page << 16:(page << 16) + len(images[k])] = images[k]
        t.write(t.vdp, to_planar(logical))
        reg(9, 0x0C if il else 0x00)
        reg(2, 0x3F if il else 0x1F | (page << 5))
        reg(1, 0x40)
        print(name)
        was_il = il
        time.sleep(interval)
        n += 1


def main():
    import argparse
    from live9918 import board_args, open_board

    ap = argparse.ArgumentParser(description="show the G7 pictures or the LINE wireframe on a V9938 build")
    ap.add_argument("show", nargs="?", choices=("gallery", "wireframe"), default="gallery")
    ap.add_argument("--interval", type=float, default=5.0, metavar="SECONDS")
    board_args(ap)
    args = ap.parse_args()
    with open_board(args) as t:
        t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
        select(t, 1)
        with probe_module.opened(probe_module.spec(args.probe_cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            if args.show == "wireframe":
                wireframe(t, p, reg, draw_only=True)
                return
            try:
                gallery(t, reg, args.interval)
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
