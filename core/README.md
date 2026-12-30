# pico9918-core

<a href="https://github.com/visrealm/pico9918-core/actions/workflows/render.yml"><img src="https://github.com/visrealm/pico9918-core/actions/workflows/render.yml/badge.svg"/></a>
<a href="https://github.com/visrealm/pico9918-core/actions/workflows/portability.yml"><img src="https://github.com/visrealm/pico9918-core/actions/workflows/portability.yml/badge.svg"/></a>
<a href="https://github.com/visrealm/pico9918-core/actions/workflows/bindings.yml"><img src="https://github.com/visrealm/pico9918-core/actions/workflows/bindings.yml/badge.svg"/></a>
<a href="https://github.com/visrealm/pico9918-core/actions/workflows/docs.yml"><img src="https://github.com/visrealm/pico9918-core/actions/workflows/docs.yml/badge.svg"/></a>
<a href="https://github.com/visrealm/pico9918-core/actions/workflows/package.yml"><img src="https://github.com/visrealm/pico9918-core/actions/workflows/package.yml/badge.svg"/></a>

`pico9918-core` is the video-chip emulation engine inside the
[PICO9918](https://github.com/visrealm/pico9918), the RP2040/RP2350 drop-in replacement
for the TMS9918A family. It is also the library you can put into another emulator: the
same bus, renderer, F18A GPU and PICO9918 extensions that run on the boards, in C11 with
no third-party runtime dependencies.

It covers the TMS9918A / TMS9928A / TMS9929A, F18A, PICO9918 and PICO9918 PRO
personalities. Each VDP instance can choose which chip it answers as; the old
`vrEmuTms9918` library remains the smaller choice for an emulator that only wants the
original hardware.

Rendering is **one scanline at a time** into a buffer you own, with nothing allocated
per line. The bus and renderer never call back into your program: drive
`pico9918_write_*` and `pico9918_scan_line` and nothing above you runs. That is what lets
the same code drive a physical PICO9918 at video rate and sit inside a desktop emulator
unchanged.

If you are putting the library into an emulator, start with the
[emulator integration guide](EMULATOR-INTEGRATION.md).
It begins with the two guest
ports and the indexed renderer, then carries the same instance through full-frame
scan-out, GPU pacing, chip personalities, the PICO9918 configuration protocol and a
debugger. The rest of this page is the shorter tour and build reference.

## What it renders

The four documented modes of the
[TMS9918A datasheet](http://www1.cs.columbia.edu/~sedwards/papers/TMS9918.pdf),
plus the [F18A](https://github.com/dnotq/f18a) superset:

| | |
|---|---|
| **Base modes** | Graphics I, Graphics II, Multicolor, Text (40 column) |
| **Base features** | sprites with magnification, fifth-sprite reporting, sprite collision, VSYNC interrupt |
| **F18A modes** | 80-column text, 24 / 30 / 48 / 60 row screens |
| **F18A tiles** | a second tile layer, per-tile palette select, position-based attributes, tile/sprite priority |
| **F18A colour** | ECM 1, 2 and 3 (one, two and three bitplanes) on both tiles and sprites, a 64-entry palette |
| **F18A scrolling** | horizontal and vertical, per-page, with split and cross-page cases |
| **F18A layers** | a bitmap layer, above or below the tiles |
| **F18A GPU** | a TMS9900 core running programs out of VRAM |

Locked, it is a TMS9918A: the enhancements are unreachable until a guest runs the
F18A unlock sequence.

## Quick start

A complete, buildable version of this is [`examples/render_frame.c`](examples/render_frame.c) -
it sets a mode up, fills the tables, renders 192 lines and writes a PPM:

```
cmake -S . -B build -DPICO9918_EXAMPLES=ON
cmake --build build --target render_frame
./build/examples/render_frame frame.ppm
```

```c
#include "pico9918.h"
#include "pico9918_util.h"

static uint32_t framebuffer[192 * TMS9918_PIXELS_X];

int main(void)
{
  // one VDP, or as many as you like - the instance reaches every call
  pico9918_t* tms9918 = pico9918_new();

  pico9918_reset(tms9918);

  // Graphics I with the default table addresses and a cleared VRAM. A system
  // emulator would not use the helpers at all: pico9918_write_addr(),
  // pico9918_write_data(), pico9918_read_status() and pico9918_read_data() are
  // the whole host bus, and a guest program writes everything else for itself.
  pico9918_initialise_gfx_i(tms9918);

  // one 8x8 glyph into pattern 1 - after initialise_gfx_i, which clears VRAM last
  static const uint8_t tile[8] = {0x3C, 0x42, 0x81, 0xA5, 0x81, 0x99, 0x42, 0x3C};
  pico9918_set_address_write(tms9918, TMS_DEFAULT_VRAM_PATT_ADDRESS + 8);
  pico9918_write_bytes(tms9918, tile, sizeof tile);

  // Graphics I gives one colour byte per eight patterns, so this colours a whole group
  pico9918_set_address_write(tms9918, TMS_DEFAULT_VRAM_COLOR_ADDRESS);
  pico9918_write_byte_rpt(tms9918, pico9918_fg_bg_color(TMS_WHITE, TMS_DK_BLUE), 32);

  // a row of them
  pico9918_set_address_write(tms9918, TMS_DEFAULT_VRAM_NAME_ADDRESS);
  pico9918_write_byte_rpt(tms9918, 1, 32);

  pico9918_write_register_value(tms9918, TMS_REG_1, TMS_R1_RAM_16K | TMS_R1_DISP_ACTIVE);

  // Nothing is drawn until you ask, and nothing allocates per line. scan_line
  // renders into an internal buffer and returns the flags this line raised;
  // line_source and line_bytes are how you reach what it drew. This picture-only
  // example ignores the flags. An emulator merges them through the frame layer.
  for (uint16_t y = 0; y < 192; ++y)
  {
    pico9918_scan_line(tms9918, y);

    const uint8_t* line   = pico9918_line_source(tms9918);
    const uint32_t pixels = pico9918_line_bytes(tms9918);
    for (uint32_t x = 0; x < pixels; ++x)
    {
      // a palette index, not a colour. 0x0rgb comes back, four bits a channel.
      framebuffer[y * pixels + x] = pico9918_default_palette(line[x] & 0x0F);
    }
  }

  pico9918_destroy(tms9918);
  return 0;
}
```

Built with `PICO9918_SINGLE_INSTANCE=1` - what the firmware ships - there is one VDP at a
fixed address instead: `pico9918_init()` replaces `pico9918_new()` and every call above
drops its first argument. The `PICO9918_INST` macros in `pico9918.h` spell a call that
compiles either way, which is what the examples and the tests use.

## Scanlines and pixels

The loop above reads palette *indexes* and colours them itself, which is the smaller
surface. `pico9918_frame_scanline()` is the other one: it composes a whole display
line - borders, the picture, the blanking and scanline registers, the line interrupt,
the GPU trigger and the palette LUT - into a buffer of `PICO9918_PIXEL_T`, which is
what a board's video layer wants.

The buffer is `hVirtualPixels` wide, and every mode fills the same window:

| pixels | |
|---|---|
| `0 .. hBorder-1` | left border, the backdrop colour |
| `hBorder .. hBorder+511` | the picture, always 512 pixels - a 256-wide mode is doubled into it, and unlocked 80-column text on the 8bpp tier already fills it |
| `hBorder+512 ..` | right border |

where `hBorder` is `(hVirtualPixels - 512) / 2`. A host that reads the window at a
different offset, or expects only half of it to have been written, gets the border
fill through the middle of its picture rather than an error.

A pixel is the board's format: BGR12 in 16 bits, four bits a channel, red's nibble
lowest. One policy ships and it is the platform default on target and off, so a host
converts to its own surface format rather than asking the library to render into it:

```c
framebuffer[x] = pico9918_pixel_rgb888(line[x]) | 0xff000000u;  // ARGB8888
```

Vertically the frame is a fixed height too, and `pico9918_frame_output_line()` is the
entry that keeps it that way. A host asks for output lines 0 to 479 in every mode and
gets back whether the buffer changed:

```c
for (unsigned y = 0; y < 480; ++y)
  if (pico9918_frame_output_line(tms9918, y, &params, line)) convert(line);
  present(y, converted);
```

Everything vertical is behind that call. Normally two output lines share one rendered
line, so the second returns `false` and a host presents its existing conversion again.
In double-rows mode there are 480 rendered lines instead of 240 and every call returns
`true`. The CRT-scanlines setting darkens every second output line and is applied in
there as well, which is why the return is "did the pixels change" rather than "was this
a repeat" - a dimmed repeat needs converting again.

So a host never sees `vPixelScale`, double rows, row-30 mode or the scanline setting.
`pico9918_frame_scanline()` below it renders one *virtual* line and is what the board
and interlaced SCART drive instead, a line at a time as their DMA asks for them.

Every `PICO9918_*` symbol in `platform/` is `#ifndef`-guarded, so a host *can* replace
the policy - but the scanline is laid out in 32-bit words holding two pixels, and the
80-column palette build stages through `uint16_t`, so a wider pixel is not a supported
substitution. The generated `pico9918_build_config.h` records the width the library was
compiled with and the public headers assert against it, so a mismatch is a compile
error rather than a wrongly strided buffer.

## The GPU

An F18A's GPU is a TMS9900 that guest software arms by writing VR55, and it has to run
somewhere. Give the library a rate and it runs it for you:

```c
pico9918_gpu_set_clock(tms9918, PICO9918_GPU_IPS_PRO);
```

That is the whole integration - a host that sets a rate calls no other GPU entry point.
The library runs a slice per scanline, re-derived each frame, and also runs one from
inside the register write that *arms* a program. That second part matters: software
probing for an F18A writes a two-instruction self-modifying program and reads the result
back a few cycles later, so a GPU serviced only once a scanline has not run yet and the
probe intermittently reports no F18A at all.

`PICO9918_GPU_IPS_CLASSIC`, `_PRO` and `_F18A` are rough throughputs for the two board
tiers and the original hardware. A host with a thread to spare can leave the rate at zero
and run `pico9918_gpu_loop()` on that thread instead, which is what the firmware does.

## Host callbacks

The integration layer has four callbacks you can register:
`pico9918_config_set_applied_callback`, `pico9918_frame_set_config_reload_callback`,
`pico9918_gpu_set_flash_callback` and `pico9918_gpu_set_config_save_callback`. `NULL` is
the default for all four.

Where they fire depends on who paces the GPU. With a core or a thread of its own running
`pico9918_gpu_loop`, as the board has, each fires at most once a frame and never from the
scanline body. Where the library paces the GPU itself - `pico9918_gpu_set_clock`, or any
build without the hand-written Thumb core, which is every desktop one - the GPU is
serviced from inside `pico9918_frame_scanline`, and the flash and config-save callbacks
are dispatched from that service.

That means those two callbacks can fire while a desktop host is rendering a scanline. A
callback that blocks on a file or a socket stalls scan-out for as long as it takes. Do
the work elsewhere and answer later: the flash callback has
`pico9918_gpu_flash_complete` for exactly that.

## Debugging

`pico9918_debug.h` lets a memory pane, register editor and disassembler use the public
surface instead of reaching into `impl/`.

```c
uint32_t end;
uint32_t flags = pico9918_debug_region(addr, &end);   /* what is here, and how far */

pico9918_debug_read (tms9918, addr, buf, sizeof(buf));
pico9918_debug_write(tms9918, addr, buf, sizeof(buf));
pico9918_debug_reg_write(tms9918, 30, value);         /* R30, not R6 */
```

None of it disturbs the machine: no address latch moves, no read-ahead is consumed, no
status is cleared. Two things are worth knowing before you use it.

**The map is the backing state, not the map a GPU program sees.** Every byte appears
exactly once, the GPU registers excepted - they are a file of their own, read with
`pico9918_gpu_reg_value()` - and it does not re-lay-out
when the chip personality changes - where a running personality mirrors four windows
across 4KB each and reads 0 in the holes. `pico9918_gpu_mem_size()` is its size.

**The register write is a store, not the device's write.** `pico9918_write_register_value`
is a protocol: on a locked device it folds the number to three bits, so asking it for R30
writes R6, and R55, R56, R50 and R63 each set something in motion. `pico9918_debug_reg_write`
stores the byte where its number says and reconciles only what the instance needs to stay
consistent. A span write refuses the register and status windows for the same reason, and
returns short at their edge, so a bulk load cannot start a GPU program by accident.

It is in the normal host build. A board turns it off, and a host that has no debugger can
do the same with `-DPICO9918_DEBUG_API=OFF`.

## Examples

`PICO9918_EXAMPLES=ON` adds these to the library's own build. Each links
`pico9918::core` and includes only the public headers, so each also builds against an
installed package: `cmake -S examples -B build-examples -DCMAKE_PREFIX_PATH=<staging>`.

| | |
|---|---|
| [`render_frame.c`](examples/render_frame.c) | Graphics I from nothing: registers, three tables, 192 lines, a PPM |
| [`host_bus.c`](examples/host_bus.c) | the same screen driven the way a guest machine drives it - two ports, four operations, and a frame interrupt acknowledged by reading the status port |
| [`f18a_modes.c`](examples/f18a_modes.c) | one name table drawn twice, locked and unlocked: ECM2, attributes by screen position, the second tile layer and both scrolls |
| [`gpu_program.c`](examples/gpu_program.c) | a program loaded into VRAM and run on the F18A's TMS9900, on a thread of its own beside a raster paced to 60Hz |

[`gpu_program.py`](examples/gpu_program.py) is the same job the other way round: one
thread, alternating bounded slices of program with lines of raster. Both shapes are
real, and which one a host wants is the decision those two files are about - a GPU
program can wait on the display, so a host that never advances the raster while one
runs waits forever. They run the same two programs, and are worth reading together.

## From Python

`bindings/python/` is the same VDP as a module: one class, the host's ports, and the frame
read back as palette indices or as RGB.

```
cmake -S . -B build -DPICO9918_PYTHON_BINDING=ON
cmake --build build
PYTHONPATH=build/bindings/python python bindings/python/test.py --png frame.png
```

```python
import pico9918

vdp = pico9918.Vdp()
vdp.write_regs([0x00, 0xE0, 0x0E, 0x80, 0x01, 0x76, 0x03, 0x04])
vdp.write_vram(0x3800, bytes(32 * 24))
frame = vdp.indices(192)          # one palette index a byte
```

It needs the default `PICO9918_SINGLE_INSTANCE=0` - a class per VDP is the point of it.

It carries the F18A's GPU as well. Unlock the chip, put a TMS9900 program in VRAM and
write its entry address to VR54 and VR55 - the low byte last, because writing that one
is what starts it:

```python
vdp.gpu_init()
vdp.unlock()
vdp.write_vram(0x1B02, program)
vdp.write_reg(0x36, 0x1B)
vdp.write_reg(0x37, 0x02)   # arms it at 0x1B02 and away it goes
vdp.gpu_step()              # runs to IDLE, then returns
```

`gpu_step()` runs the program to completion, which is fine until the program waits on
something. A GPU program can read the scanline being scanned out at `>7000`, and one
that pages a bitmap in the vertical blank polls it until the raster is somewhere safe -
so `gpu_step()` never returns, because the caller that would move the raster is the one
blocked inside it. `gpu_step_n()` is bounded and comes back with the PC kept, which is
what lets the one thread do both:

```python
while vdp.gpu_step_n(20000):
    vdp.raster()            # a display line, and the register that program is reading
```

The firmware instead gives the GPU a core of its own. A Python caller has no way to hand
it one - the GIL is held across every call into the module, deliberately - so the
interleave above is the shape to reach for here.

## Building

```sh
cmake -S . -B build
cmake --build build
```

That is the normal emulator build: multiple instances, runtime chip selection, the PRO
line width, the debug API, the 64KB map, enhanced renderer and GPU. A new instance starts
as PICO9918 PRO; call `pico9918_set_chip()` when the emulated machine has something else.
It exports the same CMake target whether it is vendored or installed:

```cmake
# vendored
add_subdirectory(external/pico9918-core)
target_link_libraries(app PRIVATE pico9918::core)

# or installed
find_package(pico9918_core CONFIG REQUIRED)
target_link_libraries(app PRIVATE pico9918::core)
```

Python 3 is needed at build time for the image assets; the library itself has no
third-party runtime dependencies. See
[BUILDING.md](BUILDING.md) for
installation, static and shared libraries, smaller host builds, Python and every
core-specific CMake setting.

## Testing

There is no `ctest` target. `tools/ci.sh` is the whole desktop gate, one subcommand a job,
and it is the same script CI runs:

```
tools/ci.sh goldens     the 18 committed frames, byte-exact
tools/ci.sh suite       115 scenes, seven properties and two GPU programs, both widths
tools/ci.sh pixels      both palette LUT layouts and the line geometry, both widths
tools/ci.sh gpu         the library-paced GPU, and the write that arms a program
tools/ci.sh gpucore     the GPU's TMS9900, instruction by instruction
tools/ci.sh debug       the debugger map, span access, registers and GPU controls
tools/ci.sh warnings    -Wall -Wextra -Werror, and every extern's __aligned matches its definition
tools/ci.sh comments    in a function body: one line, a table or a tag, blank line above
tools/ci.sh multi       the instance threaded through every signature
tools/ci.sh tms9918     the runtime TMS9918A personality against a locked F18A
tools/ci.sh chip        every runtime chip personality, narrow and wide builds
tools/ci.sh package     install static and shared packages, then consume and run both
tools/ci.sh python      the Python module against an installed library
tools/ci.sh doxygen     the API documentation
```

None of it builds for the RP2040 or RP2350 - the Pico path needs the SDK - so a green
badge here means the library is correct and portable, not that the firmware builds.

## Where it is used

First and foremost, `pico9918-core` is the engine that powers the real
[PICO9918](https://github.com/visrealm/pico9918): the drop-in TMS9918A replacement
running in the TI-99/4A, ColecoVision, MSX, NABU, CreatiVision and more. It is tested on
real hardware before every release.

It is also built into these emulators:

- [ADAMP](https://github.com/dvdh1961/ADAMP) - Coleco ADAM and ColecoVision emulator
- [Classic99](https://github.com/tursilion/classic99) - TI-99/4A emulator for Windows
- [JS99'er](https://js99er.net) ([source](https://github.com/Rasmus-M/js99er-angular)) -
  TI-99/4A emulator in the browser
- [NABU MAME](https://github.com/gtampdotcom/mame) - the MAME fork with NABU PC support
- [TiMac](https://github.com/webdeck/TiMac) - TI-99/4A emulator for macOS

[HBC-56](https://github.com/visrealm/hbc-56) uses `vrEmuTms9918`, the library this one
grew out of, to render to an SDL texture.

## Versioning

Patch releases carry bug fixes only, minor releases carry backwards-compatible features,
major releases carry breaking changes. For the library, "breaking" means a public header
change a consumer has to react to: an entry point removed or re-signatured, a struct a
host allocates, or a build-time tier changing meaning.

**From 1.3.0 on, a behaviour correction is a version bump as well.** A consumer pins a
version to get a rendering and bus surface it has tested against, so a change to what the
emulated chip *does* - a pixel, a status flag, an interrupt edge - is a minor release at
minimum and never a patch, even when the new behaviour is the more accurate one.

## Contributing

This repository is generated: the library is developed at `core/` in
[visrealm/pico9918](https://github.com/visrealm/pico9918), where a change can be measured
against a device, and split out from there. Issues and pull requests belong on that
repository - see
[CONTRIBUTING.md](CONTRIBUTING.md),
which also covers the one class of change that is easier to make here.

## License

This code is licensed under the [MIT](https://opensource.org/licenses/MIT "MIT") license
