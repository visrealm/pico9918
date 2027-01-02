#!/usr/bin/env python3
"""What a scene does to a VDP, and the addresses it does it at.

The whole suite is written against `VdpAccess` and nothing below it. Two backends
implement it - a board over SWD and an in-process library behind a pipe - and a
scene, a golden and a property cannot tell which one they are driving. That is
what makes the same 115 scenes a gate for the library on a desktop and a gate for
the firmware on hardware.
"""

import struct

from suite.access.image import png_bytes, rgb_palette, unpack_nibbles

PIXELS_X = 256
CAPTURE_ROWS = 240

# what liveTestCapture.request means, per livetest.h. Nothing here sends one: the board
# backend in the firmware repository does, and it subclasses this.
REQUEST_WINDOW = 1
REQUEST_CRC = 2

# Configuration bytes a run may want to turn, per pico9918_config.h. These two are
# the ones the renderer never re-reads: everything else in the block is picked up at
# end of frame from `tms9918->config`, which is where scenes.quiet writes.
PICO9918_CONF_CLOCK_TESTED = 4
PICO9918_CONF_CLOCK_PRESET_ID = 10
PICO9918_CONF_SAVE_FORCED = 252
PICO9918_CONF_SAVE_TO_FLASH = 255
PICO9918_CONFIG_BYTES = 256

# offsets into the VDP's own address space, per impl/pico9918_priv.h
VRAM_REGISTERS = 0x6000
VRAM_PRAM = 0x5000
VRAM_STATUS = 0xB000

LIVE_WINDOWS = {0x5: ("live.pram", 0x7F), 0x6: ("live.registers", 0x3F),
                0x7: ("live.scanline", 0x01), 0x8: ("live.dma", 0x1F),
                0xB: ("live.status", 0x0F)}
LIVE_FIELDS = tuple(name for name, _ in LIVE_WINDOWS.values())

# The V9938 base, per pico9918_config.h and v9938_render.c: its M1-M5 mode bits, the modes
# whose 256-byte line carries two pixels a byte, and G7, whose bytes are GRB332 colours
# rather than palette indices. GRB332 to 12-bit RGB as rgb12FromGrb332 does it.
V99X8_BASES = (1, 2)
V9938_G7 = 0x1C
V9938_PAIRED = (0x09, 0x10, 0x14)
GRB332_PALETTE = [bytes((((c >> 2 & 7) << 1 | (c >> 2 & 7) >> 2) * 17, ((c >> 5) << 1 | (c >> 5) >> 2) * 17,
                         (c & 3) * 5 * 17)) for c in range(256)]


class VdpAccess:
    """Everything a scene does to a VDP, in terms of two operations: read a range of
    the instance and write one.

    Separated from the transport because that is all a scene ever needed. The device
    reaches the instance over SWD and the desktop backend reaches an in-process one
    through a pipe, and neither difference reaches this far - so a scene, a golden
    and a property assert the same thing against either. A backend supplies `read`,
    `write`, `off`, `inst`, `vdp` and `_default_palette_bytes`; everything below is
    written once.

    `inst` and `vdp` are NOT interchangeable. Field offsets from `off` are
    instance-relative; the VDP's own address space starts at the instance's `vram`
    union and goes through `vdp`. Writing a scene to `inst` instead lands it on the
    scalars ahead of that union, which renders a blank instance while every read
    agrees with itself."""

    border = False

    def at(self, addr):
        """The target address behind an address of the VDP's own space, which is the
        instance's `vram` itself unless the build keeps the live state elsewhere. A
        transfer through it must stay inside one window."""
        window = LIVE_WINDOWS.get(addr >> 12) if addr < 0x10000 else None
        if window and window[0] in self.off:
            return self.inst + self.off[window[0]] + (addr & window[1])
        return self.vdp + addr

    def vram(self, addr, data):
        """write VDP address space - VRAM below 0x4000, registers at 0x6000"""
        self.write(self.at(addr), bytes(data))

    def reg(self, index, value):
        self.vram(VRAM_REGISTERS + index, bytes([value]))

    def regs(self):
        return self.read(self.at(VRAM_REGISTERS), 64)

    def gpu_regs(self):
        """Where the GPU's R0-R15 live: a board's are one symbol in scratch RAM, a
        library instance carries its own."""
        if "pico9918_gpu_regs" in self.sym:
            return self.sym["pico9918_gpu_regs"]
        return self.inst + self.off["gpuRegs"]

    def palette(self, index, rgb):
        """rgb is 12-bit 0xRGB. PRAM holds 0xFRGB big-endian - pico9918.c
        byte-swaps defaultPalette on the way in."""
        self.vram(VRAM_PRAM + index * 2, struct.pack(">H", 0xF000 | (rgb & 0x0FFF)))
        self.write(self.inst + self.off["palDirty"], b"\x01")

    def palette_all(self, entries):
        """All 64 at once, which is what a dump brings. One transfer, not 64."""
        data = b"".join(struct.pack(">H", 0xF000 | (v & 0x0FFF)) for v in entries)
        self.vram(VRAM_PRAM, data)
        self.write(self.inst + self.off["palDirty"], b"\x01")

    def default_palette(self):
        """The library's own boot palette, read out of the build under test rather
        than copied into this file where it could drift. It holds 0xFRGB and the
        library byte-swaps it on the way into PRAM."""
        if self._defaultPalette is None:
            raw = self._default_palette_bytes()
            self._defaultPalette = [struct.unpack_from("<H", raw, i * 2)[0] & 0x0FFF
                                    for i in range(64)]
        return self._defaultPalette

    def unlock(self):
        self.write(self.inst + self.off["isUnlocked"], b"\x01")
        self.write(self.inst + self.off["lockedMask"], b"\x3f")
        if "activeBase" in self.off:
            self.write(self.inst + self.off["activeBase"], b"\x00")

    def lock(self):
        """A scene inherits whatever the last one left behind, so a locked scene
        has to say so rather than assume it."""
        self.write(self.inst + self.off["isUnlocked"], b"\x00")
        self.write(self.inst + self.off["lockedMask"], b"\x07")
        if "activeBase" in self.off:
            self.write(self.inst + self.off["activeBase"], self.read(self.inst + self.off["vdpBase"], 1))

    def conf(self, index, value=None):
        """One byte of the board's running configuration."""
        addr = self.inst + self.off["config"] + index
        if value is None:
            return self.read(addr, 1)[0]
        self.write(addr, bytes([value]))

    def frame_png(self, frame=None):
        """The capture as PNG bytes, coloured by the palette the board is holding
        now. Read per capture, not once: a scene that sets its own palette - every
        dump that ships one - is a different picture under the firmware's default,
        and the picture is the whole point."""
        rows, pixels = frame or self.capture()
        width = self.width
        pram = self.read(self.at(VRAM_PRAM), 64 * 2)   # 0xFRGB, big-endian
        pal = rgb_palette(struct.unpack_from(">H", pram, i * 2)[0] for i in range(64))
        regs = self.regs()
        if "vdpBase" in self.off and self.read(self.inst + self.off["vdpBase"], 1)[0] in V99X8_BASES:
            mode = ((regs[0] & 0x0E) << 1) | ((regs[1] & 0x08) >> 2) | ((regs[1] & 0x10) >> 4)
            packed = width == PIXELS_X and mode in V9938_PAIRED
            vscale = 2
            bg = regs[7] if mode == V9938_G7 else regs[7] & 0x0F
            if mode == V9938_G7:
                pal = GRB332_PALETTE
        else:
            packed = width == PIXELS_X and regs[0] & 0x04
            vscale = 1 if regs[0] & 0x08 else 2
            bg = (regs[7] & 0x0F) | (0 if packed else (regs[24] & 0x03) << 4)
        if packed:
            pixels, width = unpack_nibbles(pixels, rows, width)
        pixels, height = pixels[:rows * width], rows
        if self.border:
            pixels, width, height = self._bordered(pixels, width, rows, bg, vscale)
        return png_bytes(width, height, pixels, pal), rows

    def _bordered(self, pixels, width, rows, bg, vscale):
        """The capture inside the 640x480 VGA frame, at the capture's own scale."""
        hscale = 512 // width
        full_w, full_h = 640 // hscale, max(rows, 480 // vscale)
        left, top = 64 // hscale, (full_h - rows) // 2
        out = bytearray([bg]) * (full_w * full_h)
        for y in range(rows):
            at = (top + y) * full_w + left
            out[at:at + width] = pixels[y * width:(y + 1) * width]
        return bytes(out), full_w, full_h

    def png(self, path, frame=None):
        data, rows = self.frame_png(frame)
        with open(path, "wb") as f:
            f.write(data)
        return rows
