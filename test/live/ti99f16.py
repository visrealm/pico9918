#!/usr/bin/env python3
"""PICO9938 GPU DEMO: a TI-99/4A cartridge of gpu-ship turning the F16 (data/gpuf16_ti99.a99).

The TI-99 has no port 2, so the F16 is drawn in the V9938's power-on palette rather than
v9938.py's: grey for the body and cyan for the cockpit.

    python ti99f16.py [out.bin]       default ../../build/dist/pico9938_gpu_demo_8.bin
"""
import os
import struct
import sys

import v9938

HERE = os.path.dirname(os.path.abspath(__file__))
COLOURS = {1: 14, 2: 7}
BANK, PIECES = 0x2000, 0x100


def pieces():
    """(VRAM address, bytes) for the GPU program, the header and the model, none across 16KB."""
    head, model, faces = v9938.ship_blobs("f16", 0)
    model = bytearray(model)
    edges = len(v9938.ship_model("f16")[2])
    for e in range(edges):
        at = v9938.SHIP_EDGES + 8 * e
        model[at] = (COLOURS[model[at] >> 4] << 4) | (model[at] & 0x0F)
    with open(os.path.join(HERE, "data", v9938.SHIP_PROGRAM), "rb") as f:
        program = f.read()
    blobs = [(v9938.SHIP_START, program), (v9938.SHIP_HEAD, head), (v9938.SHIP_FACES, faces),
             (v9938.SHIP_VERTS, bytes(model[:6 * len(v9938.ship_model("f16")[0])])),
             (v9938.SHIP_EDGES, bytes(model[v9938.SHIP_EDGES:v9938.SHIP_EDGES + 8 * edges]))]
    for addr, data in blobs:
        while data:
            n = min(len(data), 0x4000 - (addr & 0x3FFF))
            yield addr, data[:n]
            addr, data = addr + n, data[n:]


def rom():
    with open(os.path.join(HERE, "data", "gpuf16_ti99.bin"), "rb") as f:
        code = f.read().ljust(PIECES, b"\0")
    banks, bank = [], bytearray()
    for addr, data in pieces():
        while data:
            room = BANK - PIECES - len(bank) - 2 - 6
            if room < 16:
                banks.append(bank + struct.pack(">H", 0xFFFF))
                bank = bytearray()
                continue
            n = min(len(data), room & ~1)
            bank += struct.pack(">HHH", addr >> 14, (addr & 0x3FFF) | 0x4000, n) + data[:n]
            bank += b"\0" * (len(bank) & 1)
            addr, data = addr + n, data[n:]
    banks.append(bank + struct.pack(">H", 0xFFFE))
    while len(banks) & (len(banks) - 1):
        banks.append(struct.pack(">H", 0xFFFE))
    return b"".join((code + b).ljust(BANK, b"\0") for b in banks)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "build", "dist", "pico9938_gpu_demo_8.bin")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    data = rom()
    with open(out, "wb") as f:
        f.write(data)
    print("%s: %d bytes, %d banks" % (os.path.abspath(out), len(data), len(data) // BANK))
