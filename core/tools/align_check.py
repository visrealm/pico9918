# align_check.py
#
# An extern declaration carries the same __aligned() as its definition, as a gate.
#
# Copyright (c) 2026 Troy Schrapel
#
# This code is licensed under the MIT license
#
# https://github.com/visrealm/pico9918-core
#
# On x86-64 a compiler may take an array of 16 bytes or more to be 16-byte aligned. A file
# that sees only a bare declaration then stores to it with an instruction that faults
# wherever the definition's smaller __aligned() let the linker put it anywhere else.
# Running the library cannot be relied on to show that: it depends on the link.
#
# Usage: tools/align_check.py [root]   (default: the library root above this script)

import os
import re
import sys

DECLARATION = re.compile(r"^(extern\s+)?[A-Za-z_][^;={}]*?\b(\w+)\)?\s*(?:\[[^;={}]*\]\s*)*(?:;|=)")
ALIGNED = re.compile(r"__aligned\(([^()]*)\)")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def alignment(text):
    match = ALIGNED.search(text)
    return match.group(1).strip() if match else None


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

    externs = []
    defined = {}
    for dirpath, dirnames, filenames in os.walk(os.path.join(root, "src")):
        dirnames.sort()
        for name in sorted(filenames):
            if not name.endswith((".c", ".h")):
                continue
            path = os.path.join(dirpath, name)
            with open(path, "r", encoding="utf-8", errors="replace") as f:
                text = COMMENT.sub(lambda m: "\n" * m.group().count("\n"), f.read())

            for number, line in enumerate(text.splitlines(), 1):
                match = DECLARATION.match(line)
                if not match:
                    continue
                where = "%s:%d" % (os.path.relpath(path, root).replace(os.sep, "/"), number)
                if match.group(1):
                    externs.append((match.group(2), alignment(line), where))
                elif not line.startswith(("static", "typedef")):
                    defined.setdefault(match.group(2), []).append((alignment(line), where))

    compared = 0
    found = 0
    for name, declared, where in externs:
        for actual, definition in defined.get(name, []):
            compared += 1
            if declared != actual:
                print("%s: %s is declared with %s, but %s defines it with %s" %
                      (where, name, "__aligned(%s)" % declared if declared else "no __aligned",
                       definition, "__aligned(%s)" % actual if actual else "none"))
                found += 1

    if not compared:
        print("align_check: no extern matched a definition, so nothing was checked")
        return 1
    if found:
        return 1

    print("alignment: %d extern declarations agree with their definitions" % compared)
    return 0


if __name__ == "__main__":
    sys.exit(main())
