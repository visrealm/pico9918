# V9958 support on the V9938 base - high-level plan

Scope: the V9958's additions to the V9938, on image V (`PICO9918_V9938_BASE`). This document is the
map, in the shape of `V9938-PLAN.md`; each step gets its own claims list and review before
implementation.

The V9958 data book is a delta on the V9938 book: "the ones not found here have remained the same as
V9938". Text extract: `v9938-refs/text/yamaha_v9958-databook.txt` (the scan in
`reference/datasheet/V9958 datasheet.pdf` has no text layer). openMSX (`C:\Users\troy\projects\openmsx`)
is the oracle where the book is silent, as for the V9938.

Out of scope: WTE (the CPU wait), VDS (a pin select), and the deleted composite output and light pen
or mouse. Their bits are stored and otherwise ignored. The host bus is unchanged: same four ports,
same `MODE1` wiring, and no WAIT line exists on the socket or is needed.

---

## 1. What the V9958 adds

| Item | Registers | Book | openMSX |
|---|---|---|---|
| Horizontal scroll | R#26 H08-H03, R#27 H02-H00, R#25 SP2 and MSK | 5.1.1 | `CharacterConverter.cc:250-337`, `SDLRasterizer.cc:494-545`, `VDP.hh:360-395` |
| Commands in every mode | R#25 CMD (b6) | 5.1.3 | `VDPCmdEngine.cc:365-410`, `:1907-1930` |
| YJK and YAE display | R#25 YJK (b3), YAE (b4) | 5.1.4 | `BitmapConverter.cc:42-101`, `:217-285` |
| ID | S#1 bits 1-5 = 2 | 5.2 | |
| Wait, VDS | R#25 WTE (b2), VDS (b5) | 5.1.2, 6 | stored only |

R#25-R#27 reset to 0, which is V9938 behaviour. R#25 b7, R#26 b6-b7 and R#27 b3-b7 read as
"set to 0", so the write masks are 0x7F, 0x3F and 0x07.

---

## 2. Decisions

1. **YJK and YAE are PRO-only (decided 2026-12-11).** RP2040 image V has about 2.1 KB below
   `__HeapLimit`, and YJK needs a new output path in core-1 RAM. The renderer is built out of the
   RP2040 image, not tested at run time. On RP2040 the YJK and YAE bits are stored and ignored, so
   SCREEN 10-12 show as G7 RGB: wrong colours, nothing worse.
2. **Everything else is on both chips.** R#25-R#27, the ID, CMD and horizontal scroll.
3. **OPEN: one base or two.** Either a config base value (V9938 or V9958, so the ID is selectable) or
   the V9938 base always reports V9958. Recommended: a config value, since MSX2+ software reads the
   ID to pick its code path and a V9938 owner may want V9938 behaviour exactly.
4. **Register slots.** R#25 and R#27 share storage with the F18A's VR25 (T2 HSCROLL) and VR27 (T1
   HSCROLL), as R#10-R#23 already do. The (base, lock) table of `V9938-PLAN.md` 2.4 keeps one meaning
   at a time; an unlock under the V9958 base inherits the values, as it already does for R#10-R#23.

---

## 3. Steps

### S1. Registers and ID (both chips)

- `regValueMask` grows to R#27; `pico9918_v9938_write_reg` stops at 28 instead of 24.
- `pico9918_v9938_reset` clears R#25-R#27.
- `pico9918_v9938_status_peek` case 1 ORs in the ID (`2 << 1`) under the V9958 base.
- The config base value, if decision 3 goes that way, with `config_uf2.py` and config byte 205.

### S2. Commands in every mode (both chips)

- With R#25 CMD set outside G4-G7, the engine uses openMSX's `NonBitmapMode`: a byte per pixel, 256
  pixels a line, linear (never planar), address `((y & 511) << 8) | (x & 255)`; in expansion RAM
  `((y & 255) << 8) | (x & 255)`.
- In G4-G7 CMD changes nothing. With CMD clear, commands outside G4-G7 still stop as today.
- `bitmapMode()` in `v9938_cmd.c` becomes the mode select; the engine runs from flash on core 0, so
  the hot path is untouched.

### S3. Horizontal scroll (both chips)

From openMSX, which differs in shape from the book's diagrams:

- **R#26 rotates the background left** in 8-dot steps (16 in G5/G6, i.e. 8 low-res dots), wrapping
  within the page. Applied to G1, G2, G3, MC and G4-G7. **Not in text modes** (`SDLRasterizer.cc:499`).
- **R#27 shifts the whole background right** 0-7 dots (2-dot steps in G5/G6). The exposed left edge
  shows the border, and the right edge is clipped. openMSX applies it as a moved left edge
  (`getLeftBackground`), so text modes shift too: verify on the book and openMSX before writing it.
- **SP2** makes the scroll span two pages, only when R#2 bit 5 (A15) is set (`isMultiPageScrolling`).
  Tile modes take the name table at +0x8000 for the second page; bitmap modes flip the page bit.
- **MSK** widens the left border by 8 low-res dots.
- **Sprites do not scroll.**

Implementation:

- Bitmap modes: `lineG4`-`lineG7` start at an offset that wraps within the line, or across two
  pages under SP2.
- Tile modes on the locked path: the TMS renderers are shared with image T, so the scroll is built
  into image V only, or image T stops being byte-identical. First candidate: route a scrolled line
  through the unlocked path's scroll and DMA realign (`pico9918.c:3288-3350`) with
  `R#26 * 8 - R#27` as the shift, instead of a second scroll path.
- Measure section sizes against clean HEAD and run live A/B on both boards. RP2040 G6 already drops
  one line with the seven-CC magnified sprite stack.

### S4. YJK and YAE (PRO only)

- **Modes.** Only on a G6 or G7 base (`BitmapConverter.cc:84-90`), always 256 pixels wide. openMSX
  renders YJK on G4/G5 as bogus; follow it.
- **Decode** per group of four bytes, read from the planar banks as G7 reads them:
  `k = (p0 & 7) | ((p1 & 3) << 3)`, minus 32 if `p1 & 4`; `j` likewise from p2 and p3. Each pixel's
  `y = p >> 3`.
- **Colour** (openMSX, confirmed on a turbo R, differs from the book's blue in rounding):
  `r = clamp(y + j)`, `g = clamp(y + k)`, `b = clamp((5y - 2j - k + 2) / 4)`, each 0-31, then cut to
  the board's 4 bits a channel.
- **YAE.** A pixel with bit 3 set is palette entry `p >> 4` instead. G7 has no transparency, YAE
  pixels included (`SDLRasterizer.cc:371`).
- **Sprites** over YJK take palette colours, not G7's fixed ones (book 5.1.4). Check openMSX's sprite
  path for the exact rule before writing it.
- **Output.** A YJK line cannot go through the 256-entry LUT: one line holds far more than 256
  colours. It writes host pixels directly, which is a new branch in the expansion step. Price it on
  the PRO with eight mode-2 sprites before committing.

---

## 4. Gates

- Image T byte-identical. RP2040 image V: no YJK code in the link, and free RAM reported.
- The desktop suite passes, plus new cases for R#25-R#27, the ID, CMD addressing and the scroll.
- Display scenes over the probe match openMSX: each scroll register in G1, G2, G4, G5 and G7, SP2
  across pages, MSK, and on the PRO SCREEN 10, 11 and 12 pictures with sprites on top.
- Live A/B on both boards for any change to a `__time_critical_func` or the `.text`/`.data` layout.

---

## 5. Claims for adversarial review

1. R#25-R#27 can share their slots with the F18A's VR25-VR27 under the (base, lock) table with no
   path that reads one meaning while the other is live.
2. CMD in a non-bitmap mode needs only linear addressing; no other command behaviour changes.
3. Horizontal scroll can reach the locked tile modes in image V without changing image T or the
   F18A path's timing.
4. R#27 shifts text modes as well as the others; R#26 does not.
5. Sprites never scroll, in any mode or with SP2.
6. A YJK line fits the PRO's line budget with eight mode-2 sprites.
7. Leaving YJK and YAE out of RP2040 at build time leaves no runtime test on that board.
