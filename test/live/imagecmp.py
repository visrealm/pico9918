#!/usr/bin/env python3
"""Compare two firmware ELFs section by section and symbol by symbol.

    python imagecmp.py REFERENCE.elf CANDIDATE.elf [--allow TEXT ...]

Every loaded section is dumped and compared byte for byte, and the symbol tables
are compared by name, address and size. A differing byte range is allowed only
when both sides hold one of the --allow strings there (a version, branch or path
string), and every allowed range is still listed. Exit status 0 means identical
apart from listed allowances.
"""

import argparse
import os
import subprocess
import sys
import tempfile

TOOLCHAIN = os.environ.get(
    "PICO9918_TOOLCHAIN_BIN",
    os.path.expanduser("~/.pico-sdk/toolchain/15_2_Rel1/bin"))


def tool(name):
    exe = os.path.join(TOOLCHAIN, "arm-none-eabi-" + name)
    return exe + ".exe" if os.name == "nt" else exe


def sections(elf):
    out = subprocess.run([tool("objdump"), "-h", elf], capture_output=True, text=True,
                         check=True).stdout.splitlines()
    result = {}
    for i, line in enumerate(out):
        parts = line.split()
        if len(parts) >= 7 and parts[0].isdigit():
            flags = out[i + 1] if i + 1 < len(out) else ""
            if "ALLOC" in flags:
                result[parts[1]] = (int(parts[2], 16), int(parts[3], 16), "LOAD" in flags)
    return result


def section_bytes(elf, name, tmp):
    path = os.path.join(tmp, "sec.bin")
    subprocess.run([tool("objcopy"), "-O", "binary", "-j", name, elf, path], check=True,
                   capture_output=True)
    with open(path, "rb") as f:
        return f.read()


def symbols(elf):
    out = subprocess.run([tool("nm"), "-S", elf], capture_output=True, text=True,
                         check=True).stdout.splitlines()
    result = set()
    for line in out:
        parts = line.split()
        if len(parts) == 4:
            result.add((parts[3], parts[2], int(parts[0], 16), int(parts[1], 16)))
        elif len(parts) == 3:
            result.add((parts[2], parts[1], int(parts[0], 16), None))
    return result


def ranges(a, b):
    n = max(len(a), len(b))
    out, start = [], None
    for i in range(n):
        same = i < len(a) and i < len(b) and a[i] == b[i]
        if not same and start is None:
            start = i
        elif same and start is not None:
            out.append((start, i))
            start = None
    if start is not None:
        out.append((start, n))
    return out


def string_at(data, off):
    lo = off
    while lo > 0 and 32 <= data[lo - 1] < 127:
        lo -= 1
    hi = off
    while hi < len(data) and 32 <= data[hi] < 127:
        hi += 1
    return data[lo:hi].decode("ascii", "replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("reference")
    ap.add_argument("candidate")
    ap.add_argument("--allow", action="append", default=[],
                    help="a string that may differ (version, branch, path)")
    args = ap.parse_args()

    failures, allowed = [], []
    ra, rb = sections(args.reference), sections(args.candidate)
    with tempfile.TemporaryDirectory() as tmp:
        for name in sorted(set(ra) | set(rb)):
            if name not in ra or name not in rb:
                failures.append(f"section {name}: only in {'reference' if name in ra else 'candidate'}")
                continue
            (sa, va, la), (sb, vb, lb) = ra[name], rb[name]
            if va != vb or sa != sb:
                failures.append(f"section {name}: ref {sa:#x}@{va:#x}, cand {sb:#x}@{vb:#x}")
            if not (la and lb):
                continue
            da, db = section_bytes(args.reference, name, tmp), section_bytes(args.candidate, name, tmp)
            for lo, hi in ranges(da, db):
                sa_txt, sb_txt = string_at(da, min(lo, len(da) - 1)), string_at(db, min(lo, len(db) - 1))
                where = f"section {name} +{lo:#x}..{hi:#x} (addr {va + lo:#x})"
                if any(t in sa_txt or t in sb_txt for t in args.allow):
                    allowed.append(f"{where}: {sa_txt!r} -> {sb_txt!r}")
                else:
                    failures.append(f"{where}: {hi - lo} bytes")

    sa, sb = symbols(args.reference), symbols(args.candidate)
    for name, kind, addr, size in sorted(sa - sb, key=str):
        failures.append(f"symbol {name} ({kind}) {addr:#x} size {size}: only in reference")
    for name, kind, addr, size in sorted(sb - sa, key=str):
        failures.append(f"symbol {name} ({kind}) {addr:#x} size {size}: only in candidate")

    for line in allowed:
        print("ALLOWED", line)
    for line in failures:
        print("DIFF   ", line)
    print(f"{len(failures)} difference(s), {len(allowed)} allowed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
