#!/usr/bin/env python3
"""Show the V9958 demos on a board: VRAM over SWD, registers and palette through the probe's ports.

    python board.py --board pro --probe-cdc COM3 [--flash] [postcard] [coastline]

The probe cannot time a write to a scanline, so coastline scrolls the whole picture at
one speed here; the four-band parallax needs a host CPU on the line interrupt.
"""

import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LIVE = os.path.join(os.path.dirname(HERE), "live")
sys.path.insert(0, LIVE)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "core", "test"))

import probe as probe_module
from live9918 import board_args, open_board
from v9938 import CONF_MDE1_MODE, MDE1_ACTIVE_HIGH, select, to_planar

import coastline
import postcard


def pages2(page0, page1):
    """two G7 pages at their own 64KB, as R#2 finds them"""
    vram = bytearray(0x20000)
    vram[0:len(page0)] = bytes(page0)
    vram[0x10000:0x10000 + len(page1)] = bytes(page1)
    return bytes(vram)


def postcard_show(t, p, reg, seconds, image):
    g7, yjk, yae = postcard.pages(image)
    reg(1, 0x00)
    for r, v in ((0, 0x0E), (7, 0), (8, 0x0A), (9, 0x80), (23, 0), (25, 0), (26, 0), (27, 0), (2, 0x1F)):
        reg(r, v)
    palette(p, reg, 1, (0, 0, 0))
    palette(p, reg, 15, (7, 7, 7))
    t.write(t.vdp, to_planar(pages2(g7, yjk)))
    reg(1, 0x40)
    print("G7, 256 colours")
    time.sleep(seconds)
    reg(2, 0x3F)
    reg(25, 0x08)
    print("YJK")
    time.sleep(seconds)
    reg(1, 0x00)
    t.write(t.vdp, to_planar(pages2(g7, yae)))
    reg(25, 0x18)
    reg(1, 0x40)
    print("YJK + YAE, palette cycling")
    rainbow = [(7, 0, 0), (7, 4, 0), (7, 7, 0), (0, 7, 0), (0, 7, 7), (0, 0, 7), (4, 0, 7), (7, 0, 7)]
    end = time.time() + seconds
    n = 0
    while time.time() < end:
        palette(p, reg, 15, rainbow[n % len(rainbow)])
        n += 1
        time.sleep(0.07)


def coastline_show(t, p, reg, seconds, image):
    reg(1, 0x00)
    for r, v in ((0, 0x06), (7, 1), (8, 0x08), (9, 0x80), (2, 0x3F), (5, 0xEF), (11, 3), (6, 0x3F),
                 (23, 0), (25, 0x03), (26, 0), (27, 0)):
        reg(r, v)
    for i, rgb in enumerate(coastline.PALETTE):
        palette(p, reg, i, rgb)
    vram = bytearray(0x20000)
    vram[0x0000:0x0000 + 256 * 212 // 2] = coastline.page_bytes(0)
    vram[0x8000:0x8000 + 256 * 212 // 2] = coastline.page_bytes(1)
    sail, hull = coastline.sprite_patterns()
    vram[0x1F800:0x1F840] = sail + hull
    vram[0x1F600:0x1F60C] = bytes((131, 120, 0, 0, 131, 120, 4, 0, 216, 0, 0, 0))
    vram[0x1F400:0x1F420] = bytes([coastline.TOWER] * 16 + [coastline.TRUNK] * 16)
    t.write(t.vdp, bytes(vram))
    reg(1, 0x42)
    print("G4, SP2 across both pages, R#26 and R#27, MSK on")
    end, pos = time.time() + seconds, 0
    while time.time() < end:
        p.write_port(1, bytes((((pos + 7) >> 3) & 0x3F, 0x80 | 26, (-pos) & 7, 0x80 | 27)))
        pos = (pos + 1) & 511


def palette(p, reg, index, rgb):
    r, g, b = rgb
    reg(16, index)
    p.write_port(2, bytes(((r << 4) | b, g)))


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("demos", nargs="*", default=["postcard", "coastline"])
    ap.add_argument("--flash", action="store_true")
    ap.add_argument("--image", help="a photo for postcard instead of the built-in sunset")
    ap.add_argument("--seconds", type=float, default=8.0)
    board_args(ap)
    args = ap.parse_args()
    with open_board(args) as t:
        if args.flash:
            t.flash()
        t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
        select(t, 2)
        with probe_module.opened(probe_module.spec(args.probe_cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            for name in args.demos:
                {"postcard": postcard_show, "coastline": coastline_show}[name](t, p, reg, args.seconds, args.image)


if __name__ == "__main__":
    main()
