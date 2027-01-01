#!/usr/bin/env python3
"""The line a GPU palette change lands on, when the horizontal trigger wakes the GPU.

    python hsyncpal.py --board pro [--flash] [scene ...]

On the F18A the palette is read as each pixel leaves, and the trigger (R50 bit 6) comes
as a line finishes with >7000 already holding the next one (f18a_counters.vhd: the count
resets two rasters before the picture). So a program woken on line N colours line N.
Tiles and scroll were fetched a line ahead and show on N + 1.

Tursi's convert9918 per-scanline program runs first, once. Then two more, each under
every scene named:

    bands   48 colours every eight lines, copied as the GPU wakes and prepared after -
            the shape of The Blackwood Mansion's, which is what found this
    lines   one colour every line

The live build notes five entries, 0 and 47 among them, of the palette each row was converted with, so a
row the copy had not reached shows as the first right and the last wrong.
"""

import argparse
import struct
import sys

import live9918
import suite.scenes as scenes

ENTRY, BUFFER = 0x4000, 0x46C0
SCENES = ("gm1-ecm3", "gm1-t2-ecm3")


def words(*values):
    return struct.pack(">%dH" % len(values), *values)


BANDS = words(0x020E, BUFFER, 0x020F, 0x5000,                 # LI R14,buffer  LI R15,>5000
              0x0340,                                         # IDLE
              0xD020, 0x7000, 0xC040, 0x0241, 0x0700, 0x16F9,  # not a band's first line: IDLE
              0x0280, 0xC000, 0x14F6,                         # below the picture: IDLE
              *[0xCFFE] * 48,                                 # MOV *R14+,*R15+
              0x09B0, 0x0580, 0x0280, 24, 0x1601, 0x04C0,     # the next band, 0 to 23
              0xC080, 0x0582, 0x0201, BUFFER, 0x0203, 48,     # its colour is band + 1
              0xCC42, 0x0603, 0x16FD,
              0x0204, 100, 0x0604, 0x16FE,                    # and it stays busy a while
              0x0460, ENTRY)

LINES = words(0x0340, 0xD020, 0x7000, 0x0980, 0xC800, 0x5000, 0x10F9)

# Tursi's convert9918 per-scanline palette, "free for any use", from the RUN block on:
# https://github.com/tursilion/convert9918 examples/F18PerScanline9900Side.a99.txt
# It polls >7000 and >7001 rather than sleeping, and in each line's blanking loads the
# next line's sixteen colours into the bank not on show, then points VR24 at it.
TURSI_ENTRY, TURSI_LOW, TURSI_HIGH = 0x1B5C, 0x1DFE, 0x3800
TURSI = words(0x04C5, 0x0206, 0x1FFF, 0x0207, 0x47FF, 0x0208, 0x1DFE, 0x0209,
               0x3800, 0x020A, 0x5000, 0x020C, 0xF000, 0x020D, 0xFF00, 0x020E,
               0x7000, 0x978D, 0x16FE, 0xC108, 0xC15E, 0x2160, 0x1BD4, 0x16FC,
               0x2AA0, 0x1BD2, 0x22A0, 0x1BD2, 0x1302, 0x04C0, 0x1002, 0x0200,
               0x0100, 0xD800, 0x6018, 0x0203, 0x0008, 0xC3CA, 0xD034, 0xD074,
               0xD0B4, 0x06C2, 0xD080, 0x06C1, 0x0940, 0xD040, 0xCFC1, 0xCFC2,
               0x8184, 0x1602, 0xC109, 0x1002, 0x81C4, 0x14DB, 0x0603, 0x16EE,
               0x915E, 0x16DA, 0x10FD, 0x0020, 0x0001)

PROGRAMS = {"bands": (BANDS, lambda y: y // 8 + 1, 2), "lines": (LINES, lambda y: y, 1)}


def convert(board, rgb):
    """RGB444 as the palette holds it once converted: BGR, the RP2040's with green again on top."""
    r, g, b = rgb >> 8 & 15, rgb >> 4 & 15, rgb & 15
    return b << 8 | g << 4 | r


def measure(t, board, scene, name, rows=192):
    program, colour, entries = PROGRAMS[name]
    scenes.apply(t, scene)
    t.vram(ENTRY, program)
    t.gpu_start(ENTRY)
    t.wait_frames(4)
    t.write(t.capture_addr + t.off["capture.skipped"], bytes(4))
    t.reg(50, t.regs()[50] | 0x40)
    t.wait_frames(20)
    got = struct.unpack("<%dH" % (rows * 5),
                        t.read(t.capture_addr + t.off["capture.rowPalette"], rows * 10))
    times = t.read(t.capture_addr + t.off["capture.lineTimes"], rows)
    skipped = struct.unpack("<I", t.read(t.capture_addr + t.off["capture.skipped"], 4))[0]
    t.reg(50, t.regs()[50] & 0xBF)
    t.gpu_stop()
    want = [convert(board, colour(y)) for y in range(rows)]
    first = [y for y in range(rows) if got[y * 5] & 0x0FFF != want[y]]
    last = [y for y in range(rows) if entries == 2 and got[y * 5 + 4] & 0x0FFF != want[y]]
    return first, last, times, skipped, got


def tursi(t, board, rows=192):
    """Rows of the convert9918 picture with the wrong bank or the wrong colours in it."""
    scenes.apply(t, "gm2")
    packed = b"".join(bytes((0, c, c)) for c in range(rows) for _ in range(8))  # >0ABB >0CDD as AC BB DD
    first = 513  # the program leaves the low block for the high one after this many
    t.vram(TURSI_LOW, packed[:first])
    t.vram(TURSI_HIGH, packed[first:])
    t.vram(TURSI_ENTRY, TURSI)
    t.gpu_start(TURSI_ENTRY)
    t.wait_frames(20)
    got = struct.unpack("<%dH" % (rows * 5),
                        t.read(t.capture_addr + t.off["capture.rowPalette"], rows * 10))
    times = t.read(t.capture_addr + t.off["capture.lineTimes"], rows)
    _, pixels = t.capture()
    t.gpu_stop()
    bad = []
    for y in range(rows):
        row = pixels[y * t.width:(y + 1) * t.width]
        bank = max(set(row), key=row.count) >> 4 & 3
        want = convert(board, y)
        seen = [got[y * 5 + i] & 0x0FFF for i in ((0, 1) if bank == 0 else (2, 3))]
        if bank != (y + 1) % 2 or seen != [want, want]:
            bad.append((y, bank, "%03x/%03x" % tuple(seen)))
    return bad, times


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("scene", nargs="*", default=SCENES)
    ap.add_argument("--flash", action="store_true", help="program the board first")
    ap.add_argument("--dump", action="store_true", help="print what each wrong row held")
    live9918.board_args(ap)
    args = ap.parse_args()

    failed = 0
    with live9918.open_board(args) as t:
        if args.flash:
            t.flash()
        bad, times = tursi(t, args.board)
        failed += bool(bad)
        print("%-6s convert9918 per-scanline     %3d rows wrong  line max %d us, mean %.1f  %s"
              % ("WRONG" if bad else "ok", len(bad), max(times), sum(times) / len(times), bad[:6] or ""))
        for scene in args.scene:
            for name in PROGRAMS:
                first, last, times, skipped, got = measure(t, args.board, scene, name)
                bad = sorted(set(first) | set(last))
                failed += bool(bad)
                print("%-6s %-22s %-5s %3d rows wrong (first entry %d, last %d)  line max %d us, "
                      "mean %.1f, dropped %d  %s"
                      % ("ok" if not bad else "WRONG", scene, name, len(bad), len(first), len(last),
                         max(times), sum(times) / len(times), skipped, bad[:12] or ""))
                if args.dump:
                    print("   ", ["%d:%03x/%03x" % (y, got[y * 5], got[y * 5 + 4]) for y in range(20)])
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
