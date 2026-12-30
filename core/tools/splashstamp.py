# splashstamp.py
#
# Stamp the version onto the splash artwork, so the image always reads the
# version of the build it ships in.
#
# Copyright (c) 2026 Troy Schrapel
#
# This code is licensed under the MIT license
#
# https://github.com/visrealm/pico9918-core
#
# The artwork stops where the version starts. Each character of the text is
# taken from the font strip and placed after it, one blank column apart and
# standing on the bottom border row. The right edge is the artwork's left edge
# mirrored, and transparent columns after it make the width a multiple of four,
# because the renderer unpacks the splash four 2bpp pixels to a byte.
#
# The font strip is one row taller than its glyphs. That extra bottom row marks
# each glyph's columns with a run of ink, in CHARSET order, so a glyph can carry
# blank columns of its own: the 'v' keeps one on its right.
#
# Standard library only, like img2carray.py, whose PNG reader this shares.

import argparse
import struct
import zlib

from img2carray import PNG_MAGIC, PngImage

CHARSET = '0123456789.v'

EDGE = 3


def readGlyphs(font) -> dict:
    """the font strip's glyphs, each a list of rows of 0/1"""
    marker = font.height - 1
    chars = iter(CHARSET)
    glyphs = {}
    x = 0

    while x < font.width:
        if not font[x, marker]:
            x += 1
            continue

        start = x
        while x < font.width and font[x, marker]:
            x += 1

        ch = next(chars, None)
        if ch is None:
            raise SystemExit("splashstamp: the font marks more glyphs than the %d in %r"
                             % (len(CHARSET), CHARSET))
        glyphs[ch] = [[1 if font[c, y] else 0 for c in range(start, x)] for y in range(marker)]

    if len(glyphs) != len(CHARSET):
        raise SystemExit("splashstamp: the font marks %d glyphs, %r needs %d"
                         % (len(glyphs), CHARSET, len(CHARSET)))
    return glyphs


def inkIndex(font, art) -> int:
    """the artwork's palette index for the font's ink colour"""
    ink = font.palette.tobytes()[3:6]
    pal = art.palette.tobytes()
    for i in range(0, len(pal), 3):
        if pal[i:i + 3] == ink:
            return i // 3
    raise SystemExit("splashstamp: the artwork's palette has no entry for the font's ink #%s"
                     % ink.hex())


def stamp(art, glyphs, ink, text) -> list:
    """the stamped image, as rows of palette indices"""
    for ch in text:
        if ch not in glyphs:
            raise SystemExit("splashstamp: the font has no glyph for %r in %r" % (ch, text))

    textWidth = sum(len(glyphs[ch][0]) for ch in text) + len(text) - 1
    frame = art.width + textWidth + EDGE
    width = (frame + 3) & ~3
    glyphHeight = len(glyphs[text[0]])
    top = art.height - 1 - glyphHeight

    rows = []
    for y in range(art.height):
        row = [art[x, y] for x in range(art.width)]
        row += [art[art.width - 1, y]] * (frame - art.width)
        for x in range(EDGE):
            row[frame - 1 - x] = art[x, y]
        rows.append(row + [0] * (width - frame))

    x = art.width
    for ch in text:
        glyph = glyphs[ch]
        for gy, line in enumerate(glyph):
            for gx, on in enumerate(line):
                if on:
                    rows[top + gy][x + gx] = ink
        x += len(glyph[0]) + 1

    return rows


def writePng(path, palette, rows) -> None:
    """an 8-bit indexed PNG: img2carray.py sizes its output from the palette, not the depth"""
    def chunk(kind, body):
        return (struct.pack('>I', len(body)) + kind + body
                + struct.pack('>I', zlib.crc32(kind + body)))

    header = struct.pack('>IIBBBBB', len(rows[0]), len(rows), 8, 3, 0, 0, 0)
    pixels = b''.join(b'\0' + bytes(row) for row in rows)

    with open(path, 'wb') as f:
        f.write(PNG_MAGIC + chunk(b'IHDR', header) + chunk(b'PLTE', palette)
                + chunk(b'IDAT', zlib.compress(pixels, 9)) + chunk(b'IEND', b''))


def main() -> int:
    parser = argparse.ArgumentParser(description='Stamp a version onto the splash artwork.')
    parser.add_argument('art', help='the artwork PNG, ending where the version starts')
    parser.add_argument('font', help='the font strip PNG')
    parser.add_argument('text', help='the text to stamp, e.g. v2.0.0')
    parser.add_argument('out', help='the stamped PNG to write')
    args = parser.parse_args()

    art = PngImage(args.art)
    font = PngImage(args.font)
    rows = stamp(art, readGlyphs(font), inkIndex(font, art), args.text)
    writePng(args.out, art.palette.tobytes(), rows)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
