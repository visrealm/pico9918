#!/usr/bin/env python3
"""Postcard: the same picture in the V9938's 256 colours, then in the V9958's YJK.

    python postcard.py out.vdp [--image photo.png]

A sunset is the hardest thing for G7's fixed GRB332 colours - the sky bands, the glow
posterises - and the easiest for YJK, which spends its bits on brightness and shares
colour across four dots. Page 0 is G7 with its caption drawn in; page 1 is YJK with
YAE, where the caption's dots set A and come from the palette, which then cycles under
a picture that does not move.

    frames   0-179   page 0, G7
    frames 180-359   page 1, YJK
    frames 360-479   page 1 again as YJK + YAE, palette 15 cycling under the caption
"""

import argparse
import math

from vdpstream import Stream, text_pixels, text_width

W, H = 256, 212
HORIZON = 122


def mix(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def sky(y):
    stops = [(0, (0.08, 0.06, 0.32)), (55, (0.55, 0.18, 0.48)), (95, (0.98, 0.45, 0.22)),
             (HORIZON, (1.0, 0.82, 0.42))]
    for (y0, c0), (y1, c1) in zip(stops, stops[1:]):
        if y <= y1:
            return mix(c0, c1, (y - y0) / (y1 - y0))
    return stops[-1][1]


def palm(x, y):
    """the palm and its island, as a silhouette"""
    if HORIZON - 14 + 6 * math.sin(x / 9.0) <= y < HORIZON + 2 and x < 92 + 4 * math.sin(y):
        return True
    t = (118 - y) / 62.0
    if 0 <= t <= 1:
        cx = 60 - 14 * t * t
        if abs(x - cx) < 3.2 - 1.4 * t:
            return True
    tx, ty = 46, 56
    for a in range(9):
        ang = math.pi * (0.1 + a * 0.2)
        for s in range(0, 34):
            px = tx + math.cos(ang) * s
            py = ty - math.sin(ang) * s * 0.6 + (s / 34.0) ** 2 * 18
            if (x - px) ** 2 + (y - py) ** 2 < (2.2 - s / 24.0) ** 2:
                return True
    return False


def bird(x, y, bx, by, s):
    dx, dy = x - bx, y - by
    return abs(dy - abs(dx) * 0.5 + s * 0.3) < 0.7 and abs(dx) < s


def scene(x, y):
    sun = (128.0, HORIZON - 8.0)
    d = math.hypot(x - sun[0], y - sun[1])
    if y < HORIZON:
        c = sky(y)
        c = mix(c, (1.0, 0.92, 0.6), max(0.0, 1 - d / 70.0) ** 2 * 0.8)
        if d < 20:
            c = (1.0, 0.97, 0.75)
        if bird(x, y, 180, 40, 6) or bird(x, y, 198, 50, 4) or bird(x, y, 168, 58, 3):
            c = (0.12, 0.05, 0.15)
    else:
        t = (y - HORIZON) / (H - HORIZON)
        c = mix((0.55, 0.3, 0.42), (0.06, 0.05, 0.22), t ** 0.6)
        spread = 12 + (y - HORIZON) * 0.7
        if abs(x - sun[0]) < spread and math.sin(y * 1.7 + x * 0.21) > 0.2:
            c = mix(c, (1.0, 0.7, 0.3), (1 - abs(x - sun[0]) / spread) * (1 - t * 0.6))
    if palm(x, y):
        c = (0.05, 0.02, 0.07)
    return c


def picture(path):
    if path:
        from PIL import Image
        img = Image.open(path).convert("RGB")
        aspect = 512 / 424.0
        w, h = img.size
        cw, ch = (round(h * aspect), h) if w / h > aspect else (w, round(w / aspect))
        img = img.crop(((w - cw) // 2, (h - ch) // 2, (w - cw) // 2 + cw, (h - ch) // 2 + ch))
        img = img.resize((W, H), Image.LANCZOS)
        return [[tuple(v / 255.0 for v in img.getpixel((x, y))) for x in range(W)] for y in range(H)]
    return [[scene(x, y) for x in range(W)] for y in range(H)]


def clamp(v, hi):
    return min(hi, max(0, v))


def diffuse(err, x, y, e):
    """Floyd-Steinberg: the error a dot could not show, onto the dots not yet chosen"""
    for dx, dy, w in ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1)):
        if 0 <= x + dx < W and y + dy < H:
            cell = err[y + dy][x + dx]
            for i in range(3):
                cell[i] += e[i] * w / 16.0


def encode_g7(pic):
    err = [[[0.0] * 3 for _ in range(W)] for _ in range(H)]
    out = []
    for y in range(H):
        for x in range(W):
            want = [pic[y][x][i] + err[y][x][i] for i in range(3)]
            r, g, b = clamp(round(want[0] * 7), 7), clamp(round(want[1] * 7), 7), clamp(round(want[2] * 3), 3)
            diffuse(err, x, y, (want[0] - r / 7, want[1] - g / 7, want[2] - b / 3))
            out.append((g << 5) | (r << 2) | b)
    return out


def yjk_rgb(y, j, k):
    return clamp(y + j, 31), clamp(y + k, 31), clamp((5 * y - 2 * j - k + 2) >> 2, 31)


def best_y(want, j, k, ys):
    """the least-squares Y for one dot, rounded both ways and clamped, as (error, Y)"""
    r, g, b = want
    y = ((r - j) + (g - k) + 1.25 * (b + 0.5 * j + 0.25 * k)) / (2 + 1.5625)
    out = None
    for v in (int(y), int(y) + 1):
        v = min(ys[-1], max(ys[0], v - (v - ys[0]) % (ys[1] - ys[0])))
        e = sum((a - c) ** 2 for a, c in zip(yjk_rgb(v, j, k), want))
        if out is None or e < out[0]:
            out = (e, v)
    return out


def encode_yjk(pic, yae):
    """four dots at a time: J and K from their average, then each dot's best Y, the error diffused"""
    err = [[[0.0] * 3 for _ in range(W)] for _ in range(H)]
    ys = range(0, 32, 2) if yae else range(32)
    out = []
    for y in range(H):
        for gx in range(0, W, 4):
            want = [[(pic[y][gx + q][i] + err[y][gx + q][i]) * 31 for i in range(3)] for q in range(4)]
            ar, ag, ab = (sum(p[i] for p in want) / 4 for i in range(3))
            ay = ab / 2 + ar / 4 + ag / 8
            j0, k0 = round(ar - ay), round(ag - ay)
            best_cost, j, k, picks = None, 0, 0, None
            for dj in range(-4, 5):
                for dk in range(-4, 5):
                    cj, ck = max(-32, min(31, j0 + dj)), max(-32, min(31, k0 + dk))
                    chosen = [best_y(p, cj, ck, ys) for p in want]
                    cost = sum(c for c, _ in chosen)
                    if best_cost is None or cost < best_cost:
                        best_cost, j, k, picks = cost, cj, ck, [v for _, v in chosen]
            low = [k & 7, (k >> 3) & 7, j & 7, (j >> 3) & 7]
            for q in range(4):
                best = picks[q]
                got = yjk_rgb(best, j, k)
                diffuse(err, gx + q, y, [(want[q][i] - got[i]) / 31 for i in range(3)])
                out.append((best << 3) | low[q])
    return out


def caption(img_bytes, text, y0, put):
    w = text_width(text, 2)
    x0 = (W - w) // 2
    for x, y in text_pixels(text, 2):
        for dx, dy in ((1, 1), (2, 2)):
            put(x0 + x + dx, y0 + y + dy, False)
    for x, y in text_pixels(text, 2):
        put(x0 + x, y0 + y, True)


def pages(image=None):
    """the three pictures: G7, plain YJK and YJK with YAE, captions drawn in"""
    pic = picture(image)
    g7  = encode_g7(pic)

    def put_g7(x, y, ink):
        g7[y * W + x] = 0xFF if ink else 0x00

    caption(g7, "V9938  256 COLOURS", 186, put_g7)

    captioned = [list(row) for row in pic]

    def put_rgb(x, y, ink):
        captioned[y][x] = (1.0, 1.0, 1.0) if ink else (0.0, 0.0, 0.0)

    caption(None, "V9958  19268 COLOURS", 186, put_rgb)
    yjk = encode_yjk(captioned, False)

    yae = encode_yjk(pic, True)

    def put_yae(x, y, ink):
        yae[y * W + x] = (yae[y * W + x] & 0x07) | 0x08 | ((15 if ink else 1) << 4)

    caption(yae, "V9958  YJK + PALETTE", 186, put_yae)
    return g7, yjk, yae


def build(image=None):
    g7, yjk, yae = pages(image)
    s = Stream()

    s.reg(0, 0x0E)
    s.reg(1, 0x00)
    s.reg(7, 0x00)
    s.reg(8, 0x0A)
    s.reg(9, 0x80)
    s.reg(23, 0)
    s.reg(25, 0)
    s.reg(26, 0)
    s.reg(27, 0)
    s.reg(2, 0x1F)
    s.palette(1, 0, 0, 0)
    s.palette(15, 7, 7, 7)
    s.vram(0x00000, g7)
    s.vram(0x10000, yjk)
    s.reg(1, 0x40)

    for _ in range(180):
        s.frame()
    s.reg(2, 0x3F)
    s.reg(25, 0x08)
    for _ in range(180):
        s.frame()
    s.reg(1, 0x00)
    s.vram(0x10000, yae)
    s.reg(25, 0x18)
    s.reg(1, 0x40)
    rainbow = [(7, 0, 0), (7, 4, 0), (7, 7, 0), (0, 7, 0), (0, 7, 7), (0, 0, 7), (4, 0, 7), (7, 0, 7)]
    for f in range(120):
        if f % 4 == 0:
            s.palette(15, *rainbow[(f // 4) % len(rainbow)])
        s.frame()
    return s


SHOTS = (10, 200, 400)

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--image", help="a photo to show instead of the built-in sunset")
    args = ap.parse_args()
    build(args.image).save(args.out)
