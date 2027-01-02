# splashcheck.py
#
# Read the version back off a generated splash and hold it to the one in
# CMakeLists.txt.
#
# Copyright (c) 2026 Troy Schrapel
#
# This code is licensed under the MIT license
#
# https://github.com/visrealm/pico9918-core
#
# It reads the C array the library compiles, not the stamped PNG, so everything
# between the artwork and the build is under test. The font must hold distinct
# glyphs that are neither blank nor solid, and the pixels must read as exactly
# one text: a font or an array read as all ones or all zeroes fails, rather than
# matching itself.
#
# What this cannot see is a font whose digits are drawn wrong. The golden splash
# is stamped with every glyph for that.

import argparse
import re

from img2carray import PngImage

CHARSET = '0123456789.v'


def fail(why):
    raise SystemExit("splashcheck: " + why)


def readFont(path) -> dict:
    """each glyph as a tuple of columns, each column a tuple of 0/1"""
    font = PngImage(path)
    rows = font.height - 1
    glyphs, run = [], []
    for x in range(font.width + 1):
        if x < font.width and font[x, rows]:
            run.append(tuple(1 if font[x, y] else 0 for y in range(rows)))
        elif run:
            glyphs.append(tuple(run))
            run = []

    if len(glyphs) != len(CHARSET):
        fail("%s holds %d glyphs, not the %d in %r" % (path, len(glyphs), len(CHARSET), CHARSET))
    if len(set(glyphs)) != len(glyphs):
        fail("%s holds two glyphs that are the same" % path)
    for ch, glyph in zip(CHARSET, glyphs):
        ink = sum(map(sum, glyph))
        if ch != '.' and ink in (0, len(glyph) * rows):
            fail("%s: the glyph for %r is blank or solid" % (path, ch))
        if not ink:
            fail("%s: the glyph for %r is blank" % (path, ch))
    return dict(zip(CHARSET, glyphs))


def readSplash(path) -> list:
    """the generated 2bpp array, as rows of palette indices"""
    source = open(path, encoding='utf-8').read()
    size = re.search(r'size\s*:\s*(\d+)px x (\d+)px', source)
    data = re.search(r'uint8_t [^;{]*\[\] = \{([^}]*)\}', source)
    if not size or not data:
        fail("%s is not a generated image" % path)

    width, height = int(size[1]), int(size[2])
    packed = [int(b, 16) for b in re.findall(r'0x[0-9a-fA-F]{2}', data[1])]
    if len(packed) * 4 != width * height:
        fail("%s holds %d bytes for %dx%d" % (path, len(packed), width, height))
    pixels = [b >> shift & 3 for b in packed for shift in (6, 4, 2, 0)]
    return [pixels[y * width:(y + 1) * width] for y in range(height)]


def texts(columns, glyphs) -> list:
    """every way the columns read as glyphs one blank column apart, with only blanks after"""
    blank = tuple([0] * len(columns[0])) if columns else ()
    if all(c == blank for c in columns):
        return ['']
    found = []
    for ch, glyph in glyphs.items():
        n = len(glyph)
        if tuple(columns[:n]) == glyph and all(c == blank for c in columns[n:n + 1]):
            found += [ch + rest for rest in texts(columns[n + 1:], glyphs)]
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description="Check a generated splash shows the version.")
    parser.add_argument('splash', help='the generated bmp_splash*.c')
    parser.add_argument('art', help='the artwork PNG it was stamped from')
    parser.add_argument('font', help='the font strip PNG')
    parser.add_argument('cmake', help='the CMakeLists.txt whose project() sets the version')
    args = parser.parse_args()

    version = re.search(r'^project\(pico9918_core VERSION (\d+\.\d+\.\d+) ',
                        open(args.cmake, encoding='utf-8').read(), re.M)
    if not version:
        fail("%s sets no version" % args.cmake)

    glyphs = readFont(args.font)
    rows = readSplash(args.splash)
    left = PngImage(args.art).width
    height = len(glyphs['v'][0])
    top = len(rows) - 1 - height
    area = [row[left:] for row in rows[top:top + height]]

    # The border colour is the gap between two glyphs; the ink is whatever else is there.
    paper = rows[top - 1][left]
    edge = max((x for x in range(len(area[0])) if any(r[x] not in (0, paper) for r in area)),
               default=-1) + 1
    if len({p for r in area for p in r[:edge]}) != 2:
        fail("%s: the text is not one ink on one background" % args.splash)
    columns = [tuple(int(r[x] != paper) for r in area) for x in range(edge)]

    read = texts(columns, glyphs)
    if read != ['v' + version[1]]:
        fail("%s reads %s, and CMakeLists.txt says v%s"
             % (args.splash, ' or '.join(read) or 'nothing', version[1]))
    print("splashcheck: %s reads %s" % (args.splash, read[0]))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
