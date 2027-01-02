#!/usr/bin/env python3
"""Parallax: a sunset landscape scrolling in eight layers and a perspective floor, in a bitmap mode.

    python parallax.py out.vdp

The V9938 scrolls a bitmap only vertically. The V9958's R#26 and R#27 scroll it
horizontally, a dot at a time, and reloading them on the line each band starts gives
every band its own speed. Each band is one layer's ridge over a flat colour - the sky,
or the solid body of the layer behind - so a band can move at any speed without
tearing what lies behind it. Below the treeline every line has its own speed, which
turns a field into a floor running away from the viewer.

G7 with SP2: a 512-dot world across pages 0 and 1, wrapping without a seam. MSK
hides the eight dots the coarse step uncovers. G7's colours are fixed, so a host
without port 2 (any TMS9918A socket) shows it as it is here.
"""

import argparse
import math

from vdpstream import Stream

W, H = 512, 212

PALETTE = [
    (1, 0, 2), (2, 1, 4), (4, 1, 4), (6, 2, 4), (7, 4, 3), (7, 6, 4), (7, 7, 6), (5, 3, 5),
    (4, 2, 4), (3, 1, 3), (2, 1, 3), (1, 0, 1), (2, 2, 1), (3, 3, 1), (1, 1, 0), (6, 5, 6)]
INK, SKY0, SKY1, SKY2, SKY3, SKY4, SUN, FAR = 0, 1, 2, 3, 4, 5, 6, 7
MID, NEAR, NEAR2, TREES, FIELD_D, FIELD_L, SOIL, CLOUD = 8, 9, 10, 11, 12, 13, 14, 15

SKY_END, FAR_END, MID_END, NEAR_END, TREE_END = 70, 104, 128, 150, 172
BANDS = ((0, 1, 8), (SKY_END, 1, 4), (FAR_END, 1, 2), (MID_END, 3, 4), (NEAR_END, 1, 1))

BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def wave(x, *terms):
    """a sum of sines repeating every 512 dots, so every layer wraps without a seam"""
    return sum(a * math.sin(2 * math.pi * k * x / W + p) for a, k, p in terms)


def wrap(dx):
    return (dx + W // 2) % W - W // 2


def sky(x, y):
    """five bands of sunset, dithered into each other"""
    stops = (SKY0, SKY1, SKY2, SKY3, SKY4)
    t = y / float(FAR_END) * (len(stops) - 1)
    i = int(t)
    if i >= len(stops) - 1:
        return stops[-1]
    return stops[i + 1] if (t - i) * 16 > BAYER[y & 3][x & 3] else stops[i]


def sky_layer(x, y):
    sun_d = math.hypot(wrap(x - 320), (y - 66) * 1.0)
    if sun_d < 15:
        return SUN
    for cx, cy, s in ((40, 22, 1.0), (180, 34, 0.7), (300, 14, 0.9), (430, 40, 0.6)):
        for ox, oy, r in ((-16, 3, 7), (-6, -2, 10), (6, -1, 9), (16, 3, 6), (0, 4, 9)):
            if wrap(x - cx - ox * s) ** 2 + ((y - cy - oy * s) * 1.6) ** 2 < (r * s) ** 2:
                lit = (y - cy - oy * s) < -r * s * 0.35
                return SKY4 if lit else CLOUD
    return sky(x, y)


def ridge(x, base, *terms):
    return base + wave(x, *terms)


def pixel(x, y):
    if y < SKY_END:
        return sky_layer(x, y)
    if y < FAR_END:
        top = ridge(x, 86, (9, 3, 0.3), (5, 7, 1.1), (2, 17, 2.0))
        peak = top + abs(wave(x, (6, 5, 0.7))) - 3
        return FAR if y >= peak else sky(x, y)
    if y < MID_END:
        top = ridge(x, 114, (6, 2, 1.7), (3, 9, 0.2))
        return MID if y >= top else FAR
    if y < NEAR_END:
        top = ridge(x, 138, (5, 4, 2.4), (2, 11, 1.0))
        if y >= top:
            return NEAR2 if (y - top) < 2 else NEAR
        return MID
    if y < TREE_END:
        base = ridge(x, 160, (3, 3, 0.9))
        for tx in range(0, W, 11):
            jitter = int(4 * math.sin(tx * 12.9898) * math.cos(tx * 4.1414))
            h = 16 + int(6 * math.sin(tx * 7.31))
            cx = tx + jitter
            dx = abs(wrap(x - cx))
            top = base - h
            if top <= y and dx <= (y - top) * 0.33 + 0.5 and ((y - top) % 4) < 3 + (dx < 1):
                return TREES
        return TREES if y >= base else NEAR
    return field(x, y)


def field(x, y):
    """rows of crop, wider apart toward the viewer, so the per-line scroll reads as depth"""
    depth = (y - TREE_END) / float(H - TREE_END)
    spacing = 6 + int(depth * 26)
    row = (x // spacing) % 2
    stripe = (x % spacing) < max(1, spacing // 3)
    if (y - TREE_END) % (2 + int(depth * 4)) == 0 and stripe:
        return SOIL
    return FIELD_L if row else FIELD_D


def grb332(index):
    r, g, b = PALETTE[index]
    return (g << 5) | (r << 2) | round(b * 3 / 7.0)


def page_bytes(page):
    """one G7 page: the world's left or right 256 dots"""
    return bytes(grb332(pixel(x, y)) for y in range(H) for x in range(page * 256, page * 256 + 256))


def scroll(pos):
    """R#26 then R#27 for a world position: the coarse step past it, then the dots back"""
    pos &= W - 1
    return ((pos + 7) >> 3) & 0x3F, (-pos) & 7


def floor_speed(y):
    depth = (y - TREE_END) / float(H - TREE_END)
    return 1.25 + depth * 2.75


def setup(s):
    s.reg(0, 0x0E)
    s.reg(1, 0x00)
    s.reg(7, 0x00)
    s.reg(8, 0x0A)
    s.reg(9, 0x80)
    s.reg(2, 0x3F)
    s.reg(23, 0)
    s.reg(25, 0x03)
    s.vram(0x00000, page_bytes(0))
    s.vram(0x10000, page_bytes(1))
    s.reg(1, 0x40)


def build(frames=600):
    s = Stream()
    setup(s)
    for f in range(frames):
        for first, num, den in BANDS:
            if first:
                s.wait_line(first)
            hi, lo = scroll(f * num // den)
            s.reg(26, hi)
            s.reg(27, lo)
        for y in range(TREE_END, H):
            s.wait_line(y)
            hi, lo = scroll(int(f * floor_speed(y)))
            s.reg(26, hi)
            s.reg(27, lo)
        s.frame()
    return s


SHOTS = (0, 150, 420)

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--frames", type=int, default=600)
    args = ap.parse_args()
    build(args.frames).save(args.out)
