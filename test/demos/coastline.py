#!/usr/bin/env python3
"""Coastline: a four-layer parallax scroll in a bitmap mode, which only the V9958 can do.

    python coastline.py out.vdp

G4 with SP2 gives a 512-dot world across pages 0 and 1. Each band reloads R#26 and
R#27 on the line it starts, so clouds, headland, sea and beach move at their own
speeds, and MSK hides the eight dots the coarse step uncovers. A sailboat sprite holds
its place while the world moves under it, because sprites do not scroll.

    frames   0-299   parallax, MSK on
    frames 300-359   MSK off, showing the column it hides
    frames 360-479   parallax, MSK on
"""

import argparse
import math

from vdpstream import Stream

W, H = 512, 212
BANDS = ((0, 1, 4), (52, 1, 2), (118, 1, 1), (164, 2, 1))   # first line, speed numerator, denominator

PALETTE = [
    (0, 0, 0), (1, 1, 4), (2, 3, 6), (4, 5, 7), (7, 7, 7), (3, 4, 5), (1, 3, 2), (0, 1, 4),
    (3, 6, 7), (7, 6, 3), (5, 4, 2), (3, 2, 1), (1, 5, 1), (6, 6, 6), (6, 1, 1), (7, 7, 4)]
SKY_DARK, SKY_MID, SKY_LIGHT, CLOUD, FAR, NEAR, SEA, FOAM = 1, 2, 3, 4, 5, 6, 7, 8
SAND, SAND_DARK, TRUNK, LEAF, TOWER, STRIPE, SUN = 9, 10, 11, 12, 13, 14, 15

BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def wave(x, *terms):
    """a sum of sines that repeats every 512 dots, so the world wraps without a seam"""
    return sum(a * math.sin(2 * math.pi * (k * x / W) + p) for a, k, p in terms)


def sky(x, y):
    t = y / 118.0 * 2.0
    d = BAYER[y & 3][x & 3] / 16.0
    return SKY_DARK if t < 0.7 + d * 0.6 else SKY_MID if t < 1.4 + d * 0.6 else SKY_LIGHT


def pixel(x, y):
    if y < 52:
        for cx, cy, size in ((60, 24, 1.0), (230, 32, 1.3), (400, 20, 0.8)):
            for ox, oy, r in ((-14, 4, 7), (-4, -2, 10), (8, 0, 9), (18, 5, 6), (0, 6, 8)):
                dx = min(abs(x - cx - ox * size), W - abs(x - cx - ox * size))
                if dx * dx + (y - cy - oy * size) ** 2 < (r * size) ** 2:
                    return CLOUD
        if math.hypot(min(abs(x - 330), W - abs(x - 330)), y - 30) < 12:
            return SUN
        return sky(x, y)
    if y < 118:
        ridge = 92 + wave(x, (10, 2, 0.0), (6, 5, 1.3), (3, 11, 2.1))
        cliff = 100 + wave(x, (8, 3, 2.0), (4, 7, 0.4))
        lx = min(abs(x - 150), W - abs(x - 150))
        if lx < 6 and y > 64 and y < cliff:
            return STRIPE if (y // 6) % 2 else TOWER
        if lx < 9 and 58 <= y <= 64:
            return SUN if lx < 4 else TOWER
        if y >= cliff:
            return NEAR
        if y >= ridge:
            return FAR
        return sky(x, y)
    if y < 164:
        if (y + int(wave(x, (2, 16, 0.0)))) % 9 == 0 and wave(x, (1, 37, y * 0.7)) > 0.3:
            return FOAM
        return SEA
    shore = 168 + wave(x, (2, 8, 1.0))
    if y < shore:
        return FOAM
    for px in (40, 210, 300, 450):
        dx = x - px
        if abs(dx) > W // 2:
            dx -= W if dx > 0 else -W
        top = 178
        if top <= y <= 210 and abs(dx - (y - 210) * 0.3) < 2:
            return TRUNK
        for a in range(7):
            ang = math.pi * (0.05 + a * 0.15)
            for s in range(18):
                fx = px + 0.3 * (top - 210) + math.cos(ang) * s
                fy = top - math.sin(ang) * s * 0.5 + (s / 18.0) ** 2 * 9
                ddx = x - fx
                if abs(ddx) > W // 2:
                    ddx -= W if ddx > 0 else -W
                if ddx * ddx + (y - fy) ** 2 < 2.2:
                    return LEAF
    return SAND_DARK if BAYER[y & 3][x & 3] < 3 else SAND


def page_bytes(page):
    out = bytearray()
    for y in range(H):
        for x in range(page * 256, page * 256 + 256, 2):
            out.append((pixel(x, y) << 4) | pixel(x + 1, y))
    return out


BOAT = ["       #        ", "       ##       ", "       ###      ", "       ####     ",
        "       #####    ", "       ######   ", "       #######  ", "       #        ",
        "################", " ############## ", "  ############  ", "", "", "", "", ""]
SAIL_ROWS = range(0, 8)


def sprite_patterns():
    sail, hull = bytearray(32), bytearray(32)
    for r, row in enumerate(BOAT):
        row = row.ljust(16)
        bits = int("".join("1" if c == "#" else "0" for c in row), 2)
        target = sail if r in SAIL_ROWS else hull
        target[r], target[16 + r] = bits >> 8, bits & 0xFF
    return sail, hull


def scroll_regs(s, pos):
    coarse = (pos + 7) >> 3
    s.reg(26, coarse & 0x3F)
    s.reg(27, (-pos) & 7)


def build():
    s = Stream()
    s.reg(0, 0x06)
    s.reg(1, 0x02)
    s.reg(7, 0x01)
    s.reg(8, 0x08)
    s.reg(9, 0x80)
    s.reg(2, 0x3F)
    s.reg(5, 0xEF)
    s.reg(11, 0x03)
    s.reg(6, 0x3F)
    s.reg(23, 0)
    s.reg(25, 0x03)
    for i, rgb in enumerate(PALETTE):
        s.palette(i, *rgb)

    s.vram(0x0000, page_bytes(0))
    s.vram(0x8000, page_bytes(1))

    sail, hull = sprite_patterns()
    s.vram(0x1F800, sail + hull)
    s.vram(0x1F600, bytes((131, 120, 0, 0, 131, 120, 4, 0, 216, 0, 0, 0)))
    s.vram(0x1F400, bytes([TOWER] * 16 + [TRUNK] * 16))
    s.reg(1, 0x42)

    for f in range(480):
        if f == 300:
            s.reg(25, 0x01)
        if f == 360:
            s.reg(25, 0x03)
        bob = int(round(1.5 * math.sin(f / 9.0)))
        s.vram(0x1F600, bytes((131 + bob, 120, 0, 0, 131 + bob, 120, 4, 0)))
        for first, num, den in BANDS:
            if first:
                s.wait_line(first)
            scroll_regs(s, (f * num // den) & (W - 1))
        s.frame()
    return s


SHOTS = (0, 100, 320, 470)

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    build().save(ap.parse_args().out)
