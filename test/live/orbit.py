"""ORBIT: a shaded planet and its moon over a starfield, drawn by the GPU in the V9938 hybrid.

data/gpuorbit.a99 runs the frames; this lays out its models, tables and parameter blocks, starts
it, and reports its frame rate or saves a picture of it. --preview draws a frame in Python
instead, through the same arithmetic as the firmware's GPU functions, with no board.

    python orbit.py                       run it on the board, frames a second every 5 s
    python orbit.py --shot orbit.png      a picture of it running
    python orbit.py --preview orbit.png   a frame drawn here, no board

On the board the arrow keys, or a gamepad's d-pad or left stick, orbit the camera.
"""

import ctypes
import math
import os
import struct
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM, START, PAGE0 = os.path.join(HERE, "data", "gpuorbit.bin"), 0x6000, 2

P_VERTS, P_NORMS, P_POLYS, P_FACES = 0x0000, 0x0100, 0x0300, 0x0700
M_VERTS, M_NORMS, M_POLYS, M_FACES = 0x0900, 0x0980, 0x0A00, 0x0B00
ST_PTS, ST_SX, ST_SY, ST_COL = 0x8000, 0x9200, 0x9800, 0x9E00
P_SX, P_SY, P_FLAGS, P_SHADE, P_DX, P_DY = 0x1000, 0x1100, 0x1200, 0x1300, 0x1400, 0x1500
M_SX, M_SY, M_FLAGS, M_SHADE, M_DX, M_DY = 0x1600, 0x1640, 0x1680, 0x16C0, 0x1700, 0x1740
P_ALL, P_FRONT, P_SRC = 0x2400, 0x2800, 0x2C00
M_ALL, M_FRONT, M_SRC, ONES, NO_EDGES = 0x1800, 0x1900, 0x1A00, 0x1B00, 0x1B10
P_PROJ, P_NPROJ, P_FACE, P_FILL, P_EDGE, P_EDGE2 = 0x2000, 0x2040, 0x2080, 0x20A0, 0x20C0, 0x20E0
M_PROJ, M_NPROJ, M_FACE, M_FILL, M_EDGE, M_EDGE2 = 0x2100, 0x2140, 0x2180, 0x21A0, 0x21C0, 0x21E0
STARS, S_PROJ, CHAIN_A, CHAIN_B, HEAD, SINE, PAL = 0x2200, 0x2240, 0x2300, 0x2340, 0x3000, 0x3100, 0x3310
JOY = 0x3032

PLANET_R, MOON_R, PLANET_Z, ORBIT_R, ORBIT_Y = 900, 300, 3200, 1500, 420
FOCAL, CENTRE, NEAR = 256, (128, 96), 16
LIGHT = (-7373, -9011, -11469)
SPIN_A, SPIN_B, ORBIT_SPEED, TILT = 0x0100, 0x0180, 0x00C0, 0x1400
STAR_COUNT, STAR_R = 768, 8000
P_PERIOD, M_PERIOD = 240, 150

PALETTE = [(0, 0, 0), (2, 2, 3), (4, 4, 5), (7, 7, 7),
           (0, 1, 2), (0, 1, 3), (0, 2, 4), (1, 3, 5), (1, 4, 6), (2, 5, 6), (3, 6, 7), (5, 7, 7),
           (2, 1, 1), (4, 2, 1), (6, 4, 2), (7, 6, 4)]

SINE_TABLE = [round(16384 * math.sin(2 * math.pi * i / 256)) for i in range(256)]


def norm(v):
    m = math.sqrt(sum(c * c for c in v))
    return tuple(c / m for c in v)


def sub(a, b):
    return tuple(x - y for x, y in zip(a, b))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def icosahedron():
    t = (1 + math.sqrt(5)) / 2
    v = [norm(p) for p in ((-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t),
                           (0, 1, -t), (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1))]
    f = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
         (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
         (8, 6, 7), (9, 8, 1)]
    return v, f


def icosphere():
    """The icosahedron with each face cut in four: 42 points and 80 faces."""
    v, f = icosahedron()
    v, mids, out = list(v), {}, []

    def mid(a, b):
        k = (min(a, b), max(a, b))
        if k not in mids:
            mids[k] = len(v)
            v.append(norm(tuple((x + y) / 2 for x, y in zip(v[a], v[b]))))
        return mids[k]

    for a, b, c in f:
        ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
        out += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
    return v, out


def dodecahedron():
    """20 points and 12 pentagons, each around the normal its five nearest points share."""
    t = (1 + math.sqrt(5)) / 2
    v = [norm(p) for p in [(x, y, z) for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)] +
         [p for a in (-1 / t, 1 / t) for b in (-t, t) for p in ((0, a, b), (a, b, 0), (b, 0, a))]]
    family = lambda p, q: [norm(c) for a in (-p, p) for b in (-q, q) for c in ((0, a, b), (a, b, 0), (b, 0, a))]
    on_face = lambda n: sorted(dot(p, n) for p in v)[-5:]
    normals = next(f for f in (family(1, t), family(t, 1)) if all(on_face(n)[4] - on_face(n)[0] < 1e-9 for n in f))
    faces = []
    for n in normals:
        near = sorted(range(20), key=lambda i: -dot(v[i], n))[:5]
        u = norm(sub(v[near[0]], tuple(dot(v[near[0]], n) * c for c in n)))
        w = cross(n, u)
        faces.append(sorted(near, key=lambda i: math.atan2(dot(v[i], w), dot(v[i], u))))
    return v, faces


def facing(points, face):
    """The face's points in the order FACES calls clockwise on screen when it faces the viewer:
    x right, y down and z away, so its winding normal points away from the viewer when seen."""
    a, b, c = (points[i] for i in face[:3])
    out = norm(tuple(sum(points[i][k] for i in face) for k in range(3)))
    return list(face) if dot(cross(sub(b, a), sub(c, a)), out) < 0 else list(reversed(face))


def model(points, faces, radius):
    faces = [facing(points, f) for f in faces]
    verts = [tuple(round(c * radius) for c in p) for p in points]
    normals = []
    for f in faces:
        a, b, c = (points[i] for i in f[:3])
        normals.append(tuple(round(-16384 * c) for c in norm(cross(sub(b, a), sub(c, a)))))
    return verts, faces, normals


def edges(faces):
    """Each edge once, as (a, b, one face, the other face)."""
    seen = {}
    for i, f in enumerate(faces):
        for a, b in zip(f, f[1:] + f[:1]):
            seen.setdefault((min(a, b), max(a, b)), []).append(i)
    return [(a, b, fs[0], fs[-1]) for (a, b), fs in seen.items()]


def c3to4(v):
    """A 3-bit channel widened to the 4 bits of a palette word, as the firmware widens the V9938's."""
    return (v << 1) | (v >> 2)


def words(values):
    return b"".join(struct.pack(">H", v & 0xFFFF) for v in values)


def stars():
    """Points on a sphere round the camera, and their colours."""
    import random
    rng = random.Random(9938)
    out = []
    for _ in range(STAR_COUNT):
        z, a = rng.uniform(-1, 1), rng.uniform(0, 2 * math.pi)
        r = math.sqrt(1 - z * z)
        out.append(tuple(round(STAR_R * c) for c in (r * math.cos(a), r * math.sin(a), z)))
    return out, [rng.choice((1, 1, 1, 2, 2, 3)) for _ in out]


def layout(yaw=0, pitch=0, periods=(P_PERIOD, M_PERIOD)):
    """(address, bytes) for everything the program reads, and the palette."""
    pv, pf, pn = model(*icosphere(), PLANET_R)
    mv, mf, mn = model(*dodecahedron(), MOON_R)
    sp, sc = stars()
    box = [0, 0, 255, 191]
    poly = lambda faces: [w for i, f in enumerate(faces) for w in [len(f), i] + [2 * p for p in f]]
    tri = lambda faces: [2 * p for f in faces for p in f[:3]]
    flat = lambda rows: [c for r in rows for c in r]
    every = lambda faces, fl: [w for a, b, f, g in edges(faces) for w in (2 * a, 2 * b, ONES - fl, ONES - fl)]
    front = lambda faces: [w for a, b, f, g in edges(faces) for w in (2 * a, 2 * b, f, g)]
    src = lambda faces, polys, size: [polys + size * i for e in edges(faces) for i in e[2:]]
    pe, me = len(edges(pf)), len(edges(mf))
    blobs = [
        (P_VERTS, words(flat(pv))), (P_NORMS, words(flat(pn))), (P_POLYS, words(poly(pf))), (P_FACES, words(tri(pf))),
        (M_VERTS, words(flat(mv))), (M_NORMS, words(flat(mn))), (M_POLYS, words(poly(mf))), (M_FACES, words(tri(mf))),
        (P_ALL, words(every(pf, P_FLAGS))), (P_FRONT, words(front(pf))), (P_SRC, words(src(pf, P_POLYS, 10))),
        (M_ALL, words(every(mf, M_FLAGS))), (M_FRONT, words(front(mf))), (M_SRC, words(src(mf, M_POLYS, 14))),
        (ONES, bytes([0xFF, 0])), (NO_EDGES, words([0] * 10)),
        (P_EDGE, words([pe, P_ALL, P_SX, P_SY, P_FLAGS, 0] + box)),
        (P_EDGE2, words([pe, P_FRONT, P_SX, P_SY, P_FLAGS, 0] + box)),
        (M_EDGE, words([me, M_ALL, M_SX, M_SY, M_FLAGS, 0] + box)),
        (M_EDGE2, words([me, M_FRONT, M_SX, M_SY, M_FLAGS, 0] + box)),
        (ST_PTS, words(flat(sp))), (ST_COL, bytes(sc)),
        (S_PROJ, words([STAR_COUNT, ST_PTS, ST_SX, ST_SY, 0] + [0] * 12 + [*CENTRE, FOCAL, NEAR])),
        (P_PROJ, words([len(pv), P_VERTS, P_SX, P_SY, 0] + [0] * 9 + [0, 0, PLANET_Z, *CENTRE, FOCAL, NEAR])),
        (P_NPROJ, words([len(pf), P_NORMS, P_DX, P_DY, P_SHADE] + [0] * 12 + [0, 0, 0, 1])),
        (P_FACE, words([len(pf), P_FACES, P_SX, P_SY, P_FLAGS])),
        (P_FILL, words([len(pf), P_POLYS, P_SX, P_SY, P_FLAGS, 0] + box + [0])),
        (M_PROJ, words([len(mv), M_VERTS, M_SX, M_SY, 0] + [0] * 9 + [0, 0, PLANET_Z, *CENTRE, FOCAL, NEAR])),
        (M_NPROJ, words([len(mf), M_NORMS, M_DX, M_DY, M_SHADE] + [0] * 12 + [0, 0, 0, 1])),
        (M_FACE, words([len(mf), M_FACES, M_SX, M_SY, M_FLAGS])),
        (M_FILL, words([len(mf), M_POLYS, M_SX, M_SY, M_FLAGS, 0] + box + [0])),
        (STARS, words([STAR_COUNT, ST_SX, ST_SY, ST_COL, 0, 0] + box + [0])),
        (CHAIN_A, words([2, S_PROJ, 2, P_PROJ, 2, P_NPROJ, 3, P_FACE, 2, M_PROJ, 2, M_NPROJ, 3, M_FACE, 0])),
        (CHAIN_B, words([6, STARS] + [4, P_FILL, 0x30, NO_EDGES, 4, M_FILL, 0x30, NO_EDGES] + [0])),
        (HEAD, words([0, 0, PAGE0 + 1, 0, 0, 0, SPIN_A, SPIN_B, ORBIT_SPEED, TILT, len(pf), len(mf), 0,
                      *periods, 0, 0, 0, 0, pe, me, yaw, pitch, 0, 0, 0])),
        (SINE, words(SINE_TABLE + SINE_TABLE[:1])),
        (PAL, words([(c3to4(r) << 8) | (c3to4(g) << 4) | c3to4(b) for r, g, b in PALETTE])),
    ]
    spans = sorted((a, a + len(b)) for a, b in blobs)
    assert all(e <= s for (_, e), (s, _) in zip(spans, spans[1:])), "the layout overlaps"
    assert all(e <= 0x3E00 or s >= 0x7000 for s, e in spans) and spans[-1][1] <= 0x10000
    assert HEAD + 0x40 <= SINE and len(pf) == 80 and len(mf) == 12
    return blobs, (pv, pf, pn), (mv, mf, mn), (sp, sc)


# --- the frame in Python, through the firmware's arithmetic ---

def q14(a, b):
    """gpuorbit.a99's MulQ14: magnitudes multiplied and shifted, the sign put back."""
    r = (abs(a) * abs(b)) >> 14
    return -r if (a ^ b) < 0 else r


def sine(a):
    """gpuorbit.a99's Sine: the table, interpolated by the angle's low byte."""
    i, f = (a >> 8) & 255, a & 255
    d = SINE_TABLE[(i + 1) & 255] - SINE_TABLE[i]
    q = (abs(d) * f) >> 8
    return SINE_TABLE[i] + (-q if d < 0 else q)


def sincos(a):
    return sine(a), sine((a + 0x4000) & 0xFFFF)


def matrix(turn, tilt):
    sa, ca = sincos(turn)
    sb, cb = sincos(tilt)
    return [ca, 0, sa, q14(sb, sa), cb, -q14(sb, ca), -q14(cb, sa), sb, q14(cb, ca)]


def rotate(m, v):
    return [q14(m[3 * i], v[0]) + q14(m[3 * i + 1], v[1]) + q14(m[3 * i + 2], v[2]) for i in range(3)]


def mat_mul(a, b):
    return [q14(a[3 * i], b[j]) + q14(a[3 * i + 1], b[3 + j]) + q14(a[3 * i + 2], b[6 + j])
            for i in range(3) for j in range(3)]


def light_row(m):
    return [q14(m[j], LIGHT[0]) + q14(m[3 + j], LIGHT[1]) + q14(m[6 + j], LIGHT[2]) for j in range(3)]


def project(points, m, move, focal, near):
    def tdiv(a, b):
        q = abs(a) // abs(b)
        return -q if (a < 0) != (b < 0) else q

    out = []
    for p in points:
        px = ((m[0] * p[0] + m[1] * p[1] + m[2] * p[2]) >> 14) + move[0]
        py = ((m[3] * p[0] + m[4] * p[1] + m[5] * p[2]) >> 14) + move[1]
        pz = ((m[6] * p[0] + m[7] * p[1] + m[8] * p[2]) >> 14) + move[2]
        if pz >= max(near, 1):
            out.append((CENTRE[0] + tdiv(px * focal, pz), CENTRE[1] + tdiv(py * focal, pz), pz))
        else:
            out.append((None, None, pz))
    return out


def fill(img, pts, colour):
    ys = [p[1] for p in pts]
    for y in range(max(min(ys), 0), min(max(ys), 191) + 1):
        xs = []
        for i in range(len(pts)):
            (xa, ya), (xb, yb) = pts[i][:2], pts[(i + 1) % len(pts)][:2]
            if ya > yb:
                xa, ya, xb, yb = xb, yb, xa, ya
            if ya <= y <= yb:
                if ya == yb:
                    xs += [xa, xb]
                else:
                    d = (xb - xa) * (y - ya)
                    xs.append(xa + (abs(d) // (yb - ya)) * (1 if d >= 0 else -1))
        for x in range(max(min(xs), 0), min(max(xs), 255) + 1):
            img[y * 256 + x] = colour


def tdiv(a, b):
    q = abs(a) // abs(b)
    return -q if (a < 0) != (b < 0) else q


def clip(p, box):
    """The firmware's clipLine: Cohen-Sutherland, dividing towards zero."""
    code = lambda x, y: (x < box[0]) | ((x > box[2]) << 1) | ((y < box[1]) << 2) | ((y > box[3]) << 3)
    while True:
        c1, c2 = code(p[0], p[1]), code(p[2], p[3])
        if not c1 | c2:
            return p
        if c1 & c2:
            return None
        at, c = (0, c1) if c1 else (2, c2)
        dx, dy = p[2] - p[0], p[3] - p[1]
        edge = box[0] if c & 1 else box[2] if c & 2 else box[1] if c & 4 else box[3]
        if c & 3:
            p[at:at + 2] = [edge, p[1] + tdiv(dy * (edge - p[0]), dx)]
        else:
            p[at:at + 2] = [p[0] + tdiv(dx * (edge - p[1]), dy), edge]


def draw_object(img, obj, cam, m, move, shift, top, base, lines):
    from v9938 import line_args, line_dots
    verts, faces, normals = obj
    screen = project(verts, mat_mul(cam, m), move, FOCAL, NEAR)
    row = light_row(m)
    shown, colour = [], []
    for f, n in zip(faces, normals):
        pts = [screen[i] for i in f]
        (ax, ay, _), (bx, by, _), (cx, cy, _) = pts[:3]
        shown.append(all(p[0] is not None for p in pts) and (bx - ax) * (cy - ay) > (by - ay) * (cx - ax))
        z = max(-32767, min(32767, (row[0] * n[0] + row[1] * n[1] + row[2] * n[2]) >> 14))
        colour.append(base + min(max(z, 0) >> shift, top))
        if shown[-1] and not lines:
            fill(img, pts, colour[-1])
    for front in (False, True) if lines else ():
        for a, b, f, g in edges(faces):
            if front and not (shown[f] or shown[g]) or screen[a][0] is None or screen[b][0] is None:
                continue
            p = clip([screen[a][0], screen[a][1], screen[b][0], screen[b][1]], (0, 0, 255, 191))
            for x, y in line_dots(*line_args(*p)) if p else []:
                img[y * 256 + x] = max(colour[f], colour[g])


def preview_frame(frame, yaw=0, pitch=0):
    """G4's page, a colour a pixel, as the GPU leaves it after drawing frame `frame` (from 1), with
    the camera held at `yaw` and `pitch`."""
    _, planet, moon, (sp, sc) = layout()
    cam = matrix(yaw, pitch)
    a, b, o = (frame * SPIN_A) & 0xFFFF, (frame * SPIN_B) & 0xFFFF, (frame * ORBIT_SPEED) & 0xFFFF
    so, co = sincos(o)
    rel = rotate(cam, (q14(co, ORBIT_R), q14(so, ORBIT_Y), q14(so, ORBIT_R)))
    img = bytearray(256 * 192)
    for (x, y, _), c in zip(project(sp, cam, (0, 0, 0), FOCAL, NEAR), sc):
        if x is not None and 0 <= x <= 255 and 0 <= y <= 191:
            img[y * 256 + x] = c
    jobs = [(planet, cam, matrix(a, TILT), (0, 0, PLANET_Z), 11, 7, 4, frame // P_PERIOD & 1),
            (moon, cam, matrix(b, a), (rel[0], rel[1], rel[2] + PLANET_Z), 12, 3, 12, frame // M_PERIOD & 1)]
    for job in (jobs[::-1] if rel[2] >= 0 else jobs):
        draw_object(img, *job)
    return img


def save_png(path, img, width=256):
    from PIL import Image
    pic = Image.frombytes("P", (width, len(img) // width), bytes(img))
    pic.putpalette([round(c * 255 / 7) for rgb in PALETTE for c in rgb] + [0] * (768 - 48))
    pic.resize((pic.width * 3, pic.height * 3), Image.NEAREST).save(path)


# --- on the board ---

def start(t, p, reg, frames=0, yaw=0, pitch=0):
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
    t.write(t.vdp, bytes(0x20000))
    blobs = layout(yaw, pitch)[0]
    for at, data in blobs:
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


class Controls:
    """The arrow keys and the first gamepad as the program's joystick bits: 1 left, 2 right, 4 up,
    8 down. The keys are read whichever window has focus."""

    class _Pad(ctypes.Structure):
        _fields_ = [("packet", ctypes.c_uint32), ("buttons", ctypes.c_uint16), ("lt", ctypes.c_uint8),
                    ("rt", ctypes.c_uint8), ("lx", ctypes.c_int16), ("ly", ctypes.c_int16),
                    ("rx", ctypes.c_int16), ("ry", ctypes.c_int16)]

    def __init__(self):
        self.keys = ctypes.windll.user32.GetAsyncKeyState
        try:
            self.xinput = ctypes.windll.xinput1_4.XInputGetState
        except OSError:
            self.xinput = None
        self.pad = self._Pad()

    def bits(self):
        out = sum(b for vk, b in ((0x25, 1), (0x27, 2), (0x26, 4), (0x28, 8)) if self.keys(vk) & 0x8000)
        if self.xinput and self.xinput(0, ctypes.byref(self.pad)) == 0:
            d, x, y = self.pad.buttons, self.pad.lx, self.pad.ly
            out |= (1 if d & 4 or x < -12000 else 0) | (2 if d & 8 or x > 12000 else 0)
            out |= (4 if d & 1 or y > 12000 else 0) | (8 if d & 2 or y < -12000 else 0)
        return out


def main():
    import argparse

    ap = argparse.ArgumentParser(description="ORBIT: filled, shaded polygons by the GPU in the V9938 hybrid")
    ap.add_argument("--preview", metavar="PNG", help="draw a frame here instead, no board")
    ap.add_argument("--frame", type=int, default=40, help="the frame --preview draws")
    ap.add_argument("--shot", metavar="PNG", help="save a picture of it running on the board")
    ap.add_argument("--yaw", type=lambda s: int(s, 0), default=0, help="the camera's starting turn, 16 bits")
    ap.add_argument("--pitch", type=lambda s: int(s, 0), default=0, help="the camera's starting tilt, 16 bits")
    if not any(a.startswith("--preview") for a in os.sys.argv):
        from live9918 import board_args
        board_args(ap)
    args = ap.parse_args()

    if args.preview:
        save_png(args.preview, preview_frame(args.frame, args.yaw, args.pitch))
        return

    import probe as probe_module
    from live9918 import open_board
    from v9938 import CONF_MDE1_MODE, MDE1_ACTIVE_HIGH, select

    with open_board(args) as t:
        t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
        select(t, 1)
        with probe_module.opened(probe_module.spec(args.probe_cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            start(t, p, reg, args.frame if args.shot else 0, args.yaw & 0xFFFF, args.pitch & 0xFFFF)
            time.sleep(1)
            if args.shot:
                while shown(t) != args.frame:
                    time.sleep(0.1)
                t.wait_frames(2)
                rows, data = t.capture()
                top = (rows - 192) // 2 if rows > 192 else 0
                got = b"".join(data[(top + y) * t.width:(top + y) * t.width + 256] for y in range(192))
                save_png(args.shot, got)
                want = preview_frame(args.frame, args.yaw, args.pitch)
                print("frame %d: %d of %d pixels differ from the preview" %
                      (args.frame, sum(a != b for a, b in zip(got, want)), len(want)))
                return
            controls, held = Controls(), 0
            try:
                while True:
                    was, at = shown(t), time.time()
                    while time.time() - at < 5:
                        if controls.bits() != held:
                            held = controls.bits()
                            t.write(t.vdp + JOY, words([held]))
                        time.sleep(0.01)
                    print("%.1f frames a second" % (((shown(t) - was) & 0xFFFF) / (time.time() - at)))
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
