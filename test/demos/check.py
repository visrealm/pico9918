#!/usr/bin/env python3
"""Build every demo's stream, play it through the library, and compare frames with goldens.json.

    python check.py --player <player.exe>             compare
    python check.py --player <player.exe> --update    rewrite goldens.json
    python check.py --player <player.exe> --png DIR   also save the frames as PNG (needs Pillow)

The frames are full output pixels, so a golden here pins what the board shows - YJK
colour included, which the live harness's indexed capture cannot see.
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile

import coastline
import postcard

HERE = os.path.dirname(os.path.abspath(__file__))
GOLDENS = os.path.join(HERE, "goldens.json")
DEMOS = {"postcard": postcard, "coastline": coastline}


def frames(player, name, module, work):
    stream = os.path.join(work, name + ".vdp")
    module.build().save(stream)
    out = os.path.join(work, name)
    os.makedirs(out, exist_ok=True)
    subprocess.run([player, stream, out] + [str(f) for f in module.SHOTS], check=True, stdout=subprocess.DEVNULL)
    return {f: os.path.join(out, "frame%04d.ppm" % f) for f in module.SHOTS}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--player", required=True)
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--png", metavar="DIR")
    args = ap.parse_args()

    want = {} if args.update or not os.path.exists(GOLDENS) else json.load(open(GOLDENS))
    got, failures = {}, 0
    with tempfile.TemporaryDirectory() as work:
        for name, module in DEMOS.items():
            for f, path in frames(args.player, name, module, work).items():
                key = "%s/%d" % (name, f)
                got[key] = hashlib.sha256(open(path, "rb").read()).hexdigest()
                if args.png:
                    from PIL import Image
                    os.makedirs(args.png, exist_ok=True)
                    Image.open(path).save(os.path.join(args.png, "%s-%04d.png" % (name, f)))
                if not args.update and want.get(key) != got[key]:
                    failures += 1
                    print("FAIL %s" % key)

    if args.update:
        json.dump(got, open(GOLDENS, "w"), indent=1, sort_keys=True)
        print("wrote %d goldens" % len(got))
        return 0
    print("%d frames, %d failures" % (len(got), failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
