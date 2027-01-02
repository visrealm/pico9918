# V9958 demos

Two demos of what only a V9958 does, built as port traffic so the same stream is a
test on the desktop and, later, a ROM.

- **postcard**: one picture as G7's 256 colours, then as YJK with YAE. The caption is
  palette dots set by A, and the palette cycles under a picture that does not move.
  `--image photo.png` shows your own picture instead of the built-in sunset.
- **coastline**: G4 with SP2, a 512-dot world, and four bands reloading R#26 and R#27
  on the line they start. MSK goes off for a second to show the column it hides. The
  boat is a sprite, and sprites do not scroll.

```
cmake -S test/demos -B build-demos -G Ninja -DCMAKE_C_FLAGS=-O2
cmake --build build-demos
python test/demos/check.py --player build-demos/player            compare with goldens.json
python test/demos/check.py --player build-demos/player --png out  and save the frames
python test/demos/check.py --player build-demos/player --update   after a deliberate change
```

`player` replays a stream through `pico9918_frame_scanline`, the board's own frame
path, so a frame is the colour the board shows. The live harness captures the indexed
line, which for YJK holds only markers and palette dots, so YJK colour is pinned here
and in `core/test/v9938spr`.

Palette writes go through port 2, so on a board they need MDE1 wired and enabled.
