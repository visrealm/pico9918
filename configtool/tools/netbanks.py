#
# Project: pico9918
#
# Packs data into a bank file for configtool/src/net-banks.bas
#
# Copyright (c) 2026 Troy Schrapel
#
# This code is licensed under the MIT license
#
# https://github.com/visrealm/pico9918
#

import argparse
import os
import sys
import zlib

BANK_BYTES = 16384
BANK_TRAILER = 3


def bank_sum(data):
    """sum = rotate left(sum) + byte, 16 bits: what BANKSUM in net-banks.bas does"""
    total = 0
    for byte in data:
        total = ((total << 1) & 0xffff | total >> 15) + byte & 0xffff
    return total


def pack(banks, first_bank=2, bank_bytes=BANK_BYTES):
    """Return (file contents, 4 byte id) for a list of banks, each up to BANK_TRAILER less than bank_bytes."""
    if bank_bytes % 128 or not 128 <= bank_bytes <= BANK_BYTES:
        raise ValueError("bank size {0} is not a multiple of 128 up to {1}".format(bank_bytes, BANK_BYTES))
    payload = bank_bytes - BANK_TRAILER
    if first_bank + len(banks) > 255:
        raise ValueError("too many banks: {0} from bank {1}".format(len(banks), first_bank))
    body = bytearray()
    for number, data in enumerate(banks, first_bank):
        if len(data) > payload:
            raise ValueError("bank {0} has {1} bytes, {2} fit".format(number, len(data), payload))
        bank = bytes(data).ljust(payload, b"\0") + bytes([number])
        body += bank + bank_sum(bank).to_bytes(2, "little")
    ident = zlib.crc32(body).to_bytes(4, "little")
    header = b"CVBANK" + bytes([first_bank, len(banks)]) + ident
    return header.ljust(128, b"\0") + bytes(body), ident


def id_statement(ident, bank_bytes=BANK_BYTES):
    return "CONST #BANK_BYTES = {0}\n".format(bank_bytes) + "bankFileId:\n  DATA BYTE {0}\n".format(", ".join("${0:02x}".format(b) for b in ident))


def names_statement(names):
    """Where bankFileOpen looks, in order: names in the adapter's store folder, or addresses."""
    lines = []
    for name in names:
        if not 0 < len(name) < 256 or '"' in name:
            raise ValueError("bad name: {0}".format(name))
        lines.append("  DATA BYTE {0}\n".format(len(name)))
        lines += ['  DATA BYTE "{0}"\n'.format(name[i:i + 60]) for i in range(0, len(name), 60)]
    return "bankFileNames:\n" + "".join(lines) + "  DATA BYTE 0\n"


def main():
    parser = argparse.ArgumentParser(description="Pack files into a bank file for net-banks.bas. "
                                     "Each file starts a new bank and takes as many as it needs.")
    parser.add_argument("-o", "--outfile", required=True, help="the bank file")
    parser.add_argument("-i", "--idfile", help="also write the #BANK_BYTES, bankFileId and bankFileNames statements to this .bas file")
    parser.add_argument("-f", "--first", type=int, default=2, help="number of the first bank (default 2)")
    parser.add_argument("-s", "--size", type=int, default=BANK_BYTES, help="bytes in a bank, a multiple of 128 (default {0})".format(BANK_BYTES))
    parser.add_argument("-n", "--name", action="append", help="where the program looks for the bank file: "
                        "a name in the adapter's store folder, or an http(s) address. "
                        "Give it more than once for more places (default: the name of the outfile)")
    parser.add_argument("files", nargs="+")
    args = parser.parse_args()

    payload = args.size - BANK_TRAILER
    banks = []
    for name in args.files:
        with open(name, "rb") as f:
            data = f.read()
        print("bank {0:3}: {1}, {2} bytes".format(args.first + len(banks), name, len(data)))
        banks += [data[i:i + payload] for i in range(0, max(len(data), 1), payload)]
    contents, ident = pack(banks, args.first, args.size)
    with open(args.outfile, "wb") as f:
        f.write(contents)
    if args.idfile:
        with open(args.idfile, "w") as f:
            f.write(id_statement(ident, args.size) + names_statement(args.name or [os.path.basename(args.outfile)]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
