"""F16: a filled, lit, rotating jet, its faces depth sorted by the GPU in the V9938 hybrid.

data/gpuf16.a99 runs the frames: it projects, culls and lights the jet's faces, sorts the visible
ones far to near into depth buckets and fills them. This builds the model from data/f16.obj (the
body and the cockpit), lays out its tables, starts it, and reports its frame rate or saves a
picture of it. --preview draws a frame in Python instead, through the same arithmetic.

    python f16.py                       run it on the board, frames a second every 5 s
    python f16.py --shot j.png          a picture of it running
    python f16.py --preview j.png       a frame drawn here, no board
"""

import math
import os
import struct
import time

from orbit import SINE_TABLE, cross, dot, fill, norm, project, q14, sub, words

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM, START, PAGE0 = os.path.join(HERE, "data", "gpuf16.bin"), 0x6000, 2
PARTS = {"MainBody_Cone": 2, "Cockpit_Mesh": 13}
SHADES = {2: 11, 13: 3}

SX, SY, ZOUT, FLAGS, SHADE, DXY, NEXT, HEADS, OUT = (0x0000, 0x0560, 0x0AC0, 0x1010, 0x12D0, 0x1840, 0x1DB0,
                                                     0x2320, 0x2420)
PTS, NORMS, FSRC, TRI = 0x9000, 0xA000, 0xC000, 0x6400
VPROJ, NPROJ, FACEB, CHAIN_A, FILLB, HEAD, SINE = 0xE100, 0xE140, 0xE180, 0xE1A0, 0xE1C0, 0xF000, 0xF100

FOCAL, CENTRE, NEAR = 256, (128, 96), 16
RADIUS, DISTANCE = 760, 2200
BUCKETS, KEY_BASE, KEY_SHIFT = 128, 4 * (DISTANCE - RADIUS), 6
LIGHT = (12288, -9011, -5734)
SPIN, TILT_SPEED, TILT = 0x0100, 0x00A0, 0x1800

PALETTE = [(0, 0, 0), (3, 3, 4),
           (0, 0, 1), (0, 1, 1), (1, 1, 2), (1, 2, 2), (2, 2, 3), (2, 3, 3), (3, 3, 4), (3, 4, 4),
           (4, 5, 5), (5, 6, 6), (7, 7, 7),
           (1, 1, 0), (3, 2, 0), (6, 5, 2)]


def load():
    """Welded points in the screen's frame (x right, y down, z ahead, nose ahead) and the faces as
    (four point indices, base colour, outward normal); bigger faces are fanned into triangles and
    a triangle repeats its last point, so every face is four points."""
    raw, faces, part = [], [], None
    with open(os.path.join(HERE, "data", "f16.obj")) as f:
        for line in f:
            w = line.split()
            if not w:
                continue
            if w[0] == "o":
                part = w[1]
            elif w[0] == "v":
                x, y, z = map(float, w[1:4])
                raw.append((z, -y, x))
            elif w[0] == "f" and part in PARTS:
                faces.append(([int(v.split("/")[0]) - 1 for v in w[1:]], PARTS[part]))
    used = sorted({i for f, _ in faces for i in f})
    lo = [min(raw[i][k] for i in used) for k in range(3)]
    hi = [max(raw[i][k] for i in used) for k in range(3)]
    mid = [(a + b) / 2 for a, b in zip(lo, hi)]
    scale = RADIUS / max(math.dist(raw[i], mid) for i in used)
    at = {i: tuple(round((raw[i][k] - mid[k]) * scale) for k in range(3)) for i in used}
    index = {p: n for n, p in enumerate(dict.fromkeys(at.values()))}
    points = list(index)
    out = []
    for face, colour in faces:
        ring = list(dict.fromkeys(index[at[i]] for i in face))[::-1]
        if len(ring) < 3:
            continue
        for k in range(1, len(ring) - 1, 2):
            quad = [ring[0]] + ring[k:k + 3]
            if len(quad) < 4:
                quad.append(quad[-1])
            p = [points[i] for i in quad]
            n = cross(sub(p[1], p[0]), sub(p[2], p[0]))
            if dot(n, n) == 0:
                continue
            out.append((quad, colour, tuple(round(-16384 * c) for c in norm(n))))
    return points, out


def layout():
    """(address, bytes) for everything the program reads."""
    points, faces = load()
    n, f = len(points), len(faces)
    box = [0, 0, 255, 191]
    blobs = [
        (PTS, words([c for p in points for c in p])),
        (NORMS, words([c for _, _, nrm in faces for c in nrm])),
        (FSRC, words([w for i, (quad, colour, _) in enumerate(faces)
                      for w in [(colour << 8) | SHADES[colour], i] + [2 * p for p in quad]])),
        (TRI, words([2 * p for quad, _, _ in faces for p in quad[:3]])),
        (VPROJ, words([n, PTS, SX, SY, ZOUT] + [0] * 9 + [0, 0, DISTANCE, *CENTRE, FOCAL, NEAR])),
        (NPROJ, words([f, NORMS, DXY, DXY, SHADE] + [0] * 12 + [0, 0, 0, 1])),
        (FACEB, words([f, TRI, SX, SY, FLAGS])),
        (CHAIN_A, words([2, VPROJ, 2, NPROJ, 3, FACEB, 0])),
        (FILLB, words([0, OUT, SX, SY, 0, 0] + box + [0])),
        (HEAD, words([0, 0, PAGE0 + 1, 0, 0, f])),
        (SINE, words(SINE_TABLE)),
    ]
    spans = sorted((a, a + len(b)) for a, b in blobs)
    assert all(e <= s for (_, e), (s, _) in zip(spans, spans[1:])), "the layout overlaps"
    assert 2 * n <= SY - SX and 2 * n <= FLAGS - ZOUT and f <= SHADE - FLAGS and 2 * f <= DXY - SHADE
    assert 2 * f <= HEADS - NEXT and 2 * BUCKETS <= OUT - HEADS and OUT + 12 * f <= 0x5000
    assert PTS + 6 * n <= NORMS and TRI + 6 * f <= 0x8000 and spans[-1][1] <= 0xFE00
    return blobs


def sincos(angle):
    return SINE_TABLE[(angle >> 8) & 255], SINE_TABLE[((angle >> 8) + 64) & 255]


def matrix(turn, tilt):
    """A turn about Y, then a tilt about X, Q14, as gpuorbit.a99's BuildMatrix."""
    sa, ca = sincos(turn)
    sb, cb = sincos(tilt)
    return [ca, 0, sa, q14(sb, sa), cb, -q14(sb, ca), -q14(cb, sa), sb, q14(cb, ca)]


def pose(frame):
    turn = (frame * SPIN) & 0xFFFF
    s, _ = sincos((frame * TILT_SPEED) & 0xFFFF)
    return matrix(turn, q14(s, TILT) & 0xFFFF)


def shade(light, base):
    light = max(-16384, min(16384, light)) + 16384
    return base + min((light * SHADES[base]) >> 15, SHADES[base] - 1)


def preview_frame(frame):
    """G4's page, a colour a pixel, as the GPU leaves it after drawing frame `frame` (from 1)."""
    points, faces = load()
    m = pose(frame)
    screen = project(points, m, (0, 0, DISTANCE), FOCAL, NEAR)
    row = [q14(m[j], LIGHT[0]) + q14(m[3 + j], LIGHT[1]) + q14(m[6 + j], LIGHT[2]) for j in range(3)]
    heads = [[] for _ in range(BUCKETS)]
    for quad, colour, n in faces:
        pts = [screen[i] for i in quad]
        if any(p[0] is None for p in pts):
            continue
        (ax, ay, _), (bx, by, _), (cx, cy, _) = pts[:3]
        if not (bx - ax) * (cy - ay) > (by - ay) * (cx - ax):
            continue
        key = max(0, min(BUCKETS - 1, (sum(p[2] for p in pts) - KEY_BASE) >> KEY_SHIFT))
        z = max(-32767, min(32767, (row[0] * n[0] + row[1] * n[1] + row[2] * n[2]) >> 14))
        heads[key].insert(0, (pts, shade(z, colour)))
    img = bytearray(256 * 192)
    for bucket in reversed(heads):
        for pts, c in bucket:
            fill(img, pts, c)
    return img


def save_png(path, img, width=256):
    from PIL import Image
    pic = Image.frombytes("P", (width, len(img) // width), bytes(img))
    pic.putpalette([round(c * 255 / 7) for rgb in PALETTE for c in rgb] + [0] * (768 - 48))
    pic.resize((pic.width * 3, pic.height * 3), Image.NEAREST).save(path)


# --- on the board ---

def start(t, p, reg, frames=0):
    """G4 pages 2 and 3, the palette, the layout and the program, then the hybrid and the GPU.
    A program left running from before is parked on an IDLE first, so it cannot draw over the
    upload."""
    for v in (0x98, 0x1C, 0x1C):
        reg(57, v)
    t.write(t.vdp + START, words([0x0340]))
    reg(54, START >> 8)
    reg(55, START & 0xFF)
    time.sleep(0.05)
    reg(1, 0)
    for r, v in ((0, 0x06), (2, 0x1F | (PAGE0 << 5)), (7, 0), (8, 0x0A), (9, 0x00), (23, 0)):
        reg(r, v)
    reg(16, 0)
    for r, g, b in PALETTE:
        p.write_port(2, bytes(((r << 4) | b, g)))
    t.write(t.vdp, bytes(0x20000))
    for at, data in layout():
        t.write(t.vdp + at, data)
    t.write(t.vdp + HEAD, words([frames]))
    with open(PROGRAM, "rb") as f:
        t.write(t.vdp + START, f.read())
    for v in (0x98, 0x1C, 0x1C):
        reg(57, v)
    reg(1, 0x40)
    reg(54, START >> 8)
    reg(55, START & 0xFF)


def shown(t):
    return struct.unpack(">H", t.read(t.vdp + HEAD + 2, 2))[0]


def main():
    import argparse

    ap = argparse.ArgumentParser(description="F16: a filled, depth sorted jet by the GPU in the V9938 hybrid")
    ap.add_argument("--preview", metavar="PNG", help="draw a frame here instead, no board")
    ap.add_argument("--frame", type=int, default=40, help="the frame --preview draws")
    ap.add_argument("--shot", metavar="PNG", help="save a picture of it running on the board")
    if not any(a.startswith("--preview") for a in os.sys.argv):
        from live9918 import board_args
        board_args(ap)
    args = ap.parse_args()

    if args.preview:
        save_png(args.preview, preview_frame(args.frame))
        return

    import probe as probe_module
    from live9918 import open_board
    from v9938 import CONF_MDE1_MODE, MDE1_ACTIVE_HIGH, select

    with open_board(args) as t:
        t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
        select(t, 1)
        with probe_module.opened(probe_module.spec(args.probe_cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            start(t, p, reg, args.frame if args.shot else 0)
            time.sleep(1)
            if args.shot:
                while shown(t) != args.frame:
                    time.sleep(0.1)
                t.wait_frames(2)
                rows, data = t.capture()
                top = (rows - 192) // 2 if rows > 192 else 0
                got = b"".join(data[(top + y) * t.width:(top + y) * t.width + 256] for y in range(192))
                save_png(args.shot, got)
                want = preview_frame(args.frame)
                print("frame %d: %d of %d pixels differ from the preview" %
                      (args.frame, sum(a != b for a, b in zip(got, want)), len(want)))
                return
            try:
                while True:
                    was, at = shown(t), time.time()
                    time.sleep(5)
                    print("%.1f frames a second" % (((shown(t) - was) & 0xFFFF) / (time.time() - at)))
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
