"""What each GPU-issued command costs on a board, for the desktop's pacing of them.

A GPU program triggers one command N times and IDLEs; the firmware's own GPU microseconds for it,
less the same loop writing a harmless address instead of the trigger, over N, is one call's cost.
Each command runs at several sizes, so a per-call and a per-unit cost can be fitted from them.

    python cmdcost.py --board 2040 --probe-cdc COM4 --clock 2 --elf <shipping elf> [--json out.json]

At --clock 2, 352MHz, the clock PICO9918_GPU_IPS_CLASSIC and _PRO are quoted at. gpuCost in
core/src/v9938/v9938_cmd.c is fitted from its output, per board.
"""

import json
import struct
import time

from orbit import words

START, DATA, BLOCK_SRC, TABLES, FLAGS = 0x2800, 0x3000, 0x2F00, 0x4000, 0x2E00
PAGE_Y = 512
TRIGGER, HARMLESS = 0x8010, 0x2DF0


def program(value, n, trigger=TRIGGER):
    """N times: copy the 16-byte block to >8020, since a command writes SY, DY and NY back to it,
    then MOVB the trigger value. Then IDLE."""
    code = [0x0201, n, 0x0200, value << 8,
            0x0202, BLOCK_SRC, 0x0203, 0x8020] + [0xCCF2] * 8 + [
            0xD800, trigger, 0x0601, 0x16F0,
            0x0340]
    return words(code)


def block(*w):
    return words(list(w) + [0] * (8 - len(w)))


def square(n, size=4):
    """N points on a grid, (x, y, z) words, for the point functions."""
    pts = []
    for i in range(n):
        pts += [(i % 16) * size, (i // 16) * size, 0]
    return pts


def cases():
    """(name, trigger, block words, [(address, bytes)], work) for every measurement."""
    out = []
    xs, ys = TABLES, TABLES + 0x800
    box = [0, 0, 255, 211]

    out.append(("info", 0x01, block(), [], {}))

    for nx, ny in ((2, 1), (64, 1), (64, 32), (200, 64), (256, 1), (256, 192)):
        out.append(("hmmv %dx%d" % (nx, ny), 0xC0, block(0, 0, 0, PAGE_Y, nx, ny, 0x1100), [],
                    {"rows": ny, "bytes": ny * ((nx + 1) // 2), "full": int(nx == 256)}))

    for nx, ny in ((2, 2), (8, 8), (32, 32)):
        out.append(("lmmm %dx%d" % (nx, ny), 0x98, block(0, PAGE_Y + 100, 16, PAGE_Y, nx, ny, 0), [],
                    {"units": nx * ny}))

    for nx in (1, 16, 200):
        out.append(("line %d" % nx, 0x70, block(0, 0, 10, PAGE_Y + 10, nx, nx // 3, 0x0500), [],
                    {"dots": nx + 1}))

    for n in (1, 16, 128):
        pts = square(n)
        params = words([n, DATA + 0x100, xs, ys, 16384, 0, 0, 0, 16384, 0, 20, 20, 14])
        out.append(("transform %d" % n, 0x20, block(DATA), [(DATA, params), (DATA + 0x100, words(pts))],
                    {"points": n}))

    for n in (1, 16, 128):
        pts = square(n)
        params = words([n, DATA + 0x100, xs, ys, 0, 16384, 0, 0, 0, 16384, 0, 0, 0, 16384, 0, 0, 200,
                        128, 100, 256, 1])
        out.append(("project %d" % n, 0x02, block(DATA), [(DATA, params), (DATA + 0x100, words(pts))],
                    {"points": n}))

    tri_x = [10, 40, 10]
    tri_y = [10, 10, 40]
    tables = [(xs, words(tri_x * 64)), (ys, words(tri_y * 64))]
    for n in (1, 16, 128):
        faces = words([0, 2, 4] * n)
        params = words([n, DATA + 0x100, xs, ys, FLAGS])
        out.append(("faces %d" % n, 0x03, block(DATA), [(DATA, params), (DATA + 0x100, faces)] + tables,
                    {"faces": n}))

    for name, n, quad in (("fill tri", 1, None), ("fill tri", 16, None), ("fill wide", 1, (0, 0, 239, 9)),
                          ("fill tall", 1, (0, 0, 9, 199)), ("fill big", 1, (0, 0, 239, 199))):
        if quad:
            x0, y0, x1, y1 = quad
            qx, qy = [x0, x1, x1, x0], [y0, y0, y1, y1]
            poly = words([0x1004, 0, 0, 2, 4, 6] * n)
            data = [(xs, words(qx)), (ys, words(qy))]
            rows, bytes_ = y1 - y0 + 1, (y1 - y0 + 1) * ((x1 - x0 + 2) // 2)
        else:
            poly = words([0x1003, 0, 0, 2, 4] * n)
            data = [(xs, words([10, 40, 10])), (ys, words([10, 10, 40]))]
            rows, bytes_ = 31, sum((31 - r + 2) // 2 for r in range(31))
        params = words([n, DATA + 0x100, xs, ys, 0, PAGE_Y] + box + [0])
        out.append(("%s %d" % (name, n), 0x04, block(DATA), [(DATA, params), (DATA + 0x100, poly)] + data,
                    {"polys": n, "rows": n * rows, "bytes": n * bytes_}))

    for name, n, ends in (("edges short", 1, (10, 10, 14, 12)), ("edges short", 32, (10, 10, 14, 12)),
                          ("edges long", 1, (0, 0, 250, 150))):
        ex, ey = [ends[0], ends[2]], [ends[1], ends[3]]
        edges = words([0x1000, 2, 0, 0] * n)
        params = words([n, DATA + 0x100, xs, ys, FLAGS, PAGE_Y] + box)
        dots = max(abs(ends[2] - ends[0]), abs(ends[3] - ends[1])) + 1
        out.append(("%s %d" % (name, n), 0x30, block(DATA),
                    [(DATA, params), (DATA + 0x100, edges), (xs, words(ex)), (ys, words(ey)),
                     (FLAGS, b"\xff" * 2)], {"lines": n, "dots": n * dots}))

    for n in (1, 16, 200):
        px, py = [(i * 7) % 250 for i in range(n)], [(i * 3) % 200 for i in range(n)]
        params = words([n, xs, ys, 0, 5, PAGE_Y] + box + [0])
        out.append(("points %d" % n, 0x06, block(DATA), [(DATA, params), (xs, words(px)), (ys, words(py))],
                    {"plots": n}))

    for k in (1, 16, 64):
        entries = words([0x03, DATA + 0x200] * k + [0])
        out.append(("chain %d" % k, 0x05, block(DATA + 0x100),
                    [(DATA + 0x100, entries), (DATA + 0x200, words([0, 0, xs, ys, FLAGS]))], {"links": k}))
    return out


def run(t, value, blk, data, n, trigger=TRIGGER):
    t.write(t.vdp + FLAGS, b"\xff" * 256)
    for at, b in data:
        t.write(t.vdp + at, b)
    t.write(t.vdp + BLOCK_SRC, blk)
    t.write(t.vdp + START, program(value, n, trigger))
    t._gpuQuiet = 0
    t.write(t.sym["gpuTimeUs"], bytes(4))
    t.write(t.inst + t.off["gpuAddress"], struct.pack("<H", START))
    t.write(t.inst + t.off["restart"], b"\x01")
    deadline = time.time() + 30
    while time.time() < deadline:
        us = t.gpu_poll()
        if us is not None:
            return us
        time.sleep(0.02)
    regs = t.read(t.vdp + 0x8000, 0x40)
    print("   hung: pc=%04x restart=%d R56=%02x ports=%s" % (
        struct.unpack("<H", t.read(t.inst + t.off["gpuAddress"], 2))[0],
        t.read(t.inst + t.off["restart"], 1)[0], t.regs()[56], regs.hex()))
    t.gpu_stop()
    raise RuntimeError("the GPU program did not finish")


def per_call(t, value, blk, data, target_us=150000):
    n = 64
    for _ in range(3):
        total = run(t, value, blk, data, n)
        base = run(t, value, blk, data, n, HARMLESS)
        each = (total - base) / n
        if total > target_us / 3 or n >= 30000:
            return each, n
        n = min(30000, max(n * 2, int(target_us / max(total / n, 0.5))))
    return each, n


def main():
    import argparse

    import probe as probe_module
    from live9918 import Live, board_args
    from v9938 import CONF_MDE1_MODE, MDE1_ACTIVE_HIGH, select

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--json", help="write the measurements here")
    ap.add_argument("--only", help="only cases whose name starts with this")
    board_args(ap)
    args = ap.parse_args()
    elf = args.elf
    if not elf:
        raise SystemExit("--elf: a shipping build, not a live-test one")

    results = []
    boot = {k: getattr(args, k) for k in ("clock", "clock_tested") if getattr(args, k) is not None}
    with Live(elf, capture=False, probe=args.probe, cdc=args.probe_cdc, boot=boot) as t:
        t.conf(CONF_MDE1_MODE, MDE1_ACTIVE_HIGH)
        select(t, 1)
        with probe_module.opened(probe_module.spec(args.probe_cdc)) as p:
            reg = lambda r, v: p.write_port(1, bytes((v, 0x80 | r)))
            reg(1, 0)
            for r, v in ((0, 0x06), (2, 0x1F | (2 << 5)), (7, 0), (8, 0x0A), (9, 0x00), (23, 0)):
                reg(r, v)
            for v in (0x98, 0x1C, 0x1C):
                reg(57, v)
            reg(1, 0x40)
            time.sleep(0.1)
            print("clock %d MHz, %s" % (t.clock_hz() // 1000000, t.label))
            for name, value, blk, data, work in cases():
                if args.only and not name.startswith(args.only):
                    continue
                each, n = per_call(t, value, blk, data)
                results.append({"name": name, "us": each, "n": n, "work": work})
                print("%-18s %9.3f us  (n=%d)" % (name, each, n))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(results, f, indent=1)


if __name__ == "__main__":
    main()
