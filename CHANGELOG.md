# Changelog

Every released version of the PICO9918 firmware and configurator, plus the version in development.
Dates are the release dates on [Releases](https://github.com/visrealm/pico9918/releases), where the
full notes and installation instructions for each version live. For per-version detail, including
which configuration setting arrived in which version, see
[Firmware Version History](https://github.com/visrealm/pico9918/wiki/Firmware-Version-History).
What is planned beyond the newest entry below is in [ROADMAP.md](ROADMAP.md).

Current firmware works on every official board: v0.3, v0.4 through v1.3, and PRO v2.0. A single
`.uf2` has carried both the RP2040 and RP2350 images since v1.1.0.

## v2.0.0 - unreleased

Not released yet; alpha 3 is the newest pre-release. A choice of VDP underneath the F18A: the board
can be a Yamaha V9938, a Sega Master System VDP or, on the PICO9918 PRO, a Yamaha V9958 instead of a
TMS9918A. It is selected in the configuration, with the TMS9918A the default.

### Added

* The V9938 as a selectable base, with 128 KB of VRAM (plus the 64 KB expansion RAM on the PICO9918
  PRO), 17-bit addressing through R#14 and the planar layout of GRAPHIC6 and GRAPHIC7.
* `GRAPHIC4` through `GRAPHIC7`, 192 or 212 lines, vertical scroll (R#23), page select, interlace
  with even/odd pages, and page blinking.
* `TEXT2` with blinking, and the TMS9918A modes on the V9938's wider table addresses.
* Sprite mode 2 in `GRAPHIC3` through `GRAPHIC7`: per-line colour, eight sprites a line, the CC,
  IC and EC bits, collision coordinates and `GRAPHIC7`'s fixed sprite colours.
* The V9938 command engine: every command and logical operation, including the CPU transfers.
* Palette writes through port 2 and indirect register writes through port 3, on boards whose host
  connector carries MODE1.
* The line interrupt on R#19, and the V9938 status registers S#0 to S#9.
* The F18A unlock still works with the V9938 selected, so F18A software and the configurator keep
  working.
* The V9958 as a selectable base on the PICO9918 PRO: the V9938 plus horizontal scroll (R#25 to R#27),
  commands in every screen mode, and the YJK and YAE colour modes.
* The Sega Master System VDP (315-5246) as a selectable base: Mode 4 with its own palette, scrolling,
  line interrupt and sprites, in 192, 224 or 240 lines, beside the TMS9918A modes.
* A Base VDP row at the top of the configurator's main menu, offering the bases the firmware has.
* The configurator restarts the PICO9918 itself when a saved setting needs it, such as a new base
  VDP, so the computer no longer has to be switched off and on. It says first that the screen will
  go blank briefly.
* A firmware update from v2.0.0 or later restarts the PICO9918 too. An update from anything older still
  ends by asking for the computer to be switched off and on.
* The SG-1000 and SC-3000 configurator updates the firmware too. A lite ROM without the firmware fits
  plain 32 KB cartridges.
* An F18A mode setting. Block refuses the F18A unlock, so software that switches to
  F18A features whenever it finds them shows its standard mode. The configurator still reaches the
  board by writing `0x99` to R57 before the unlock; configurators older than v2.0.0 cannot.
* A V9938 + GPU hybrid: `0x98` written to R57 before the unlock keeps the V9938 and adds the F18A's
  GPU, which drives the command engine at once and has drawing functions for 3D: projection,
  back-face flags, clipped edge lists, filled polygons, points, and a chain that runs a frame from
  one trigger. See [docs/V9938-GPU.md](docs/V9938-GPU.md).
* The NABU configurator updates the firmware too. It reads it through the network adapter, from the
  `.dat` beside it in the release.
* A dim `V9938` tag in the top border for a moment when software first uses the V9938's own
  registers.

### Changed

* Faster scanlines on both boards.
* The diagnostic overlay has separate `GPU` and `CMD` rows, a one-row palette, and its own setting
  for the Configuration panel, which also names the base VDP and, unless the F18A mode is Block,
  whether the F18A is locked or active.
* With four sprites a line and no fifth, status register 0 names the sprite where the scan stopped,
  as the original TMS9918A does, rather than 0. A board that allows more sprites still reports 0,
  as the F18A does.

### Known limitations

* Ports 2 and 3 (palette and indirect register writes) need a host that drives MODE1. The
  configurator checks for it when the V9938 is selected; without it the V9938 answers ports 0 and 1
  only, and software that writes ports 2 or 3 will not work.
* Reading port 2 or 3 returns what a read of port 0 or 1 would.
* Commands run at a real V9938's measured average speed, not cycle by cycle, so software that times
  them against the raster will see small differences.
* YJK pictures show four bits a channel, dithered, rather than the V9958's five.
* The Sega Master System base has no V or H counter, so software that reads them will not work.

## v1.3.2 - 2027-01-02

Fixes missing lines and band colours in some F18A software, and cut-short status reads on an
SC-3000.

### Fixed

* A palette change made by a GPU program that the horizontal trigger wakes now colours the line it
  was woken on, as on the F18A, instead of the line after. The Blackwood Mansion showed the first
  line of every eight in the previous band's colours.
* The horizontal interrupt (R19) fires as its line starts rather than once the line has been drawn,
  and also fires on lines below the picture.
* Scrolled tile layers, and ECM tiles drawn over sprites, render faster, so busy 30-row ECM3 screens
  drop fewer lines on the original PICO9918. Ghosts 'n Goblins lost one or two near the bottom.
* Reading the status register releases `/INT` once the read has finished rather than during it. On an
  SC-3000 the release could cut the read short, which upset OutRun.
* In the TI-99/4A configurator, CRT scanlines and the scanline sprite limit take effect as they are
  changed rather than only once saved.

## v1.3.1 - 2026-12-30

Fixes corrupted graphics on some machines, and brings host bus timing closer to the original
TMS9918A.

### Fixed

* A VRAM read of `0xFF` straight after a `0x00` could return `0x80` or `0x00` on some machines. The
  data bus is now driven four lines at a time. On a ColecoVision this showed as corruption in the
  configurator logo, the PiCOLECO title and other Pletter-compressed graphics.
* A read whose `/CSR` rings back high just after falling is no longer lost. v1.3.0 stopped driving
  the bus for the rest of that strobe, so the host read an undriven byte and the read did not
  count.
* MODE is sampled where the original TMS9918A takes it, about 12 ns after `/CSW` falls, so a host
  whose MODE lags `/CSW` by a few nanoseconds still reaches the control port.
* A write needs `/CSW` high for about 95 ns to end, so a notch the original TMS9918A ignores is no
  longer a second write.
* Power-on and a host reset clear R7 again, so the backdrop starts black as on the original
  TMS9918A rather than white as on the F18A. A register reset through R50 still leaves R7 at 0x1F.
* A GPU stop (R56 = 0) or a new GPU start that lands while the running program is in a DMA is no
  longer lost. The old program used to carry on.
* A register write whose second byte has bit 6 set is no longer ignored, as on the original TMS9918A
  and the F18A. Treasure of Tarmin on the TI-99/4A sets its registers this way, and its title screen
  was garbled.
* With the scanline sprite limit at 4 and no fifth sprite, status register 0 names the sprite where
  the scan stopped, as the original TMS9918A does.
* The splash shows the patch version rather than v1.3.0.

### Changed

* The RP2040 fast boot is part of the firmware source, so a build no longer needs a patched Pi Pico
  SDK to be ready in time for a console's power-on setup.

## v1.3.0 - 2026-12-05

The largest F18A release since F18A support arrived. Every display mode now runs through one shared tile pipeline instead of carrying
its own special case, so features that existed in only some modes exist in all of them, and the
shared path is faster than the per-mode code it replaced.

### Added

* Tile layer 2, horizontal and vertical scrolling, enhanced colour mode (ECM) and position-based
  attributes in every display mode, Graphics II, Multicolor and 40-column text included. These
  previously reached only Graphics I and 80-column text.
* 80-column text at eight bits a pixel on the PICO9918 PRO, which brings the tile palette select,
  ECM and the bitmap layer to TEXT80. Four bits a pixel cannot carry them, so this is a PRO
  capability; the PICO9918 keeps the packed 80-column line.
* Scanline interrupts as an interrupt source of their own, enabled by R0 bit 4 and latched in
  status register 1 until the host reads it. They previously borrowed the frame flag and R1's
  interrupt enable.
* A `RENDER` row on the performance diagnostic overlay, giving the average per-scanline render time
  in microseconds beside the frame time. The overlay font has been redrawn.
* A debugger interface in pico9918-core: hide a layer without the guest noticing, edit the GPU's
  registers and the status registers, and run the GPU to a breakpoint.
* Pre-release builds say so: the splash, the diagnostic `FWVER` row, picotool and the
  configurator's device information all show the alpha, beta or rc number. Final releases look
  exactly as before.

### Changed

* Faster per-scanline rendering in every display mode, faster GPU execution on both boards, and
  GPU block copies that no longer move a byte at a time.
* The TMS9918A and F18A emulation is now
  [pico9918-core](https://github.com/visrealm/pico9918-core), published as a library in its own
  right for emulator authors. The firmware builds the copy in `core/`, so a host and a board run
  the same renderer. Nothing about the device changes.
* The resident GPU program image is gone. It is an SPI flash command server and there is no SPI
  flash here to serve, so four of its five handlers could never do anything and the fifth
  duplicated the DMA engine. No configurator ROM or released software used it.
* Validating and saving a settings block takes the board revision alone, where it used to take a
  four-byte identity a host filled in. Three of those four bytes were facts the library already
  held: it stamps its own version, and the MCU follows the revision. Nothing about a board's
  stored settings changes, but the call and its struct do.
* The host bus interface sustains faster back-to-back reads: a scanline with nothing new to display
  no longer holds the bus off.
* The configurator ROM is sized to the firmware it carries rather than fixed at 256 KB.
* The configurator's Output menu is now Video, and CRT scanlines and Scanline sprites moved into it.
* Saving a change to the output driver, VGA mode or SCART mode now says a reboot is required, as a
  clock change already did.

### Fixed

* A stored setting holding a value the firmware does not recognise, whether stray data or a value
  saved by a later firmware, is reset on its own rather than resetting every setting. Downgrading
  from a later firmware keeps every setting this one understands.
* The backdrop and 40-column text take the tile palette select.
* A locked device masks a register write above R7 to three bits and aliases it onto R0-R7, the way
  a TMS9918A does, instead of ignoring it. Writes are still ignored where R0 bit 2 (M4) is set,
  which is the F18A's own rule, and it is the aliasing that software setting up 80 columns by
  writing VR0 through VR15 depends on.
* GPU DMA: a width or height of 0 means 256, and a transfer running past the end of the 64 KB map
  wraps into it rather than out of it. A finished transfer clears only its trigger byte at 0x8008,
  leaving 0x8009 alone.
* A brief HIGH on /CSR during a read no longer counts as a second read.
* With R50 bit 0 clear, its power-on value, ECM0 tile layer 2 covers sprites as on the F18A, where
  sprites used to show through it.
* A full-width opaque priority bitmap layer no longer hides tile layer 2, which the F18A draws over
  it.
* Status register 15 returns the value of the register a read-address write names, as the F18A
  latches it, rather than the status number R15 last selected.
* Status register 0 reports a fifth-sprite number of 0 where there is no fifth sprite, rather than
  a constant 31.
* R50 bit 2 drives the simulated scanlines, so software that asks for the effect gets it. The
  configurator setting is now the power-on default for that bit rather than a second owner of it.
* R30 holds the five bits the F18A has, and 31 lifts the scanline sprite limit, so 32 sprites
  share a line rather than 31. A write of 0, or a register reset through R50, restores the
  configured scanline sprite limit, as the F18A restores its jumper setting.
* Power-on, a host reset and a register reset through R50 all leave R7 at 0x1F, as the F18A does,
  so the backdrop is white until software sets it.
* The elapsed-time counter in status registers 6-11 counts only while R15 bit 4 is set, holds its
  count while stopped, and changes the status registers only on a snapshot. Stopping it used to
  take a snapshot, and restarting it lost the count.

## v1.2.2 - 2026-11-22

A single fix to 80-column mode.

### Fixed

* 80-column mode doubled the right pixel of a pair into the left where the left pixel was colour 0.

## v1.2.1 - 2026-11-14

Host bus timing and compatibility, and progressive SCART modes.

### Added

* Progressive SCART modes: NTSC 240p @ 60 Hz and PAL 288p @ 50 Hz, matching the non-interlaced
  output of the original TMS9918A.
* Single-target configurator builds, carrying firmware for only one board.

### Changed

* Host interface timing: `MODE` is sampled on the `/CSW` falling edge and the sampled value is acted
  on, glitches on `/CSW` are rejected before a write cycle is accepted, and the read bus is driven
  earlier.
* The host interface runs at a fixed PIO rate, independent of the system clock.
* CRT scanlines are no longer applied to SCART output.
* GPU performance improvements on the PICO9918 PRO.

### Fixed

* A display or clock change made in the configurator could be lost after a host reset, before it
  was confirmed.
* Reading any status register now exits data port palette mode.
* Tile attribute address in position-based tile attribute mode.
* Bitmap layer row stride and 14-bit address wrap now match the F18A, as does the GPU `PIX`
  instruction's bitmap layer addressing.
* GPU `SLC` with an immediate shift count above 3.

## v1.2.0 - 2026-07-12

First release with SCART RGB support out of the box.

### Added

* SCART RGB output, auto-detected at boot, giving PAL RGBs 576i @ 50 Hz through a 10-pin Sega Saturn
  A/V connector. Correct interlaced timing.
* Configurator output modes: Auto (default), VGA/HDMI and SCART, with the SCART display mode
  switchable between PAL 576i @ 50 Hz and NTSC 480i @ 60 Hz.
* Local build configuration file, so build settings no longer need `-D` flags on every invocation.
  See [Local Build Config File](BUILDING.md#local-build-config-file).

### Changed

* Clock and output changes are now confirmed on the next boot and rolled back automatically if the
  configurator is not reopened, so a setting that kills the picture undoes itself.
* Minor GPU performance improvements.
* The configurator forces a firmware upgrade when it does not detect a supported version.

## v1.1.1 - 2026-04-18

### Added

* Device mode configuration, which matches the GROMCLK and CPUCLK outputs to a specific TMS9918
  family member: TMS9918A (default), TMS992xA, TMS9118 and TMS912x. Web configurator only.
* EGA palette preset.
* NABU and CreatiVision no-cut mod documentation and STLs.

### Fixed

* Visual glitches on some devices in 48- and 60-row modes.
* UF2 block count in the web configurator.
* TI-99 bank count rounding, which affected custom SCART firmware in earlier versions.

## v1.1.0 - 2026-04-03

First release supporting the RP2350-based PICO9918 PRO.

### Added

* PICO9918 PRO (RP2350) hardware support, with detection and device information in the configurator.
* Combined `.uf2` carrying firmware for both the PICO9918 and the PRO, so one ROM updates either.
* Lite configurator builds for the TI-99, MSX and ColecoVision, without firmware update support.
* Schematics and gerbers for the v1.3 and v2.0 boards, and for the VGA v1.2 and HDMI v1.1 dongles.
* Digital A/V dongle wiring guide, FFC cable notes, and MDE1 and solder jumper documentation.

### Changed

* Interrupt timing, improving compatibility with some systems.
* The diagnostics screen timeout is now 15 seconds.

### Fixed

* Sprite collision triggering incorrectly when sprites moved off the right edge of the screen.
* Graphical glitch in multi-page mode with the colour table at address `0xX800`.

## v1.0.3 - 2026-02-15

### Added

* 48- and 60-row modes, enabled by R0 bit 3.
* Opaque sprites, via SAT entry bit 4 when global 16px sprites are enabled.
* Optional palette reset with the register reset command: write `0xC0` to VR `0x32`.
* Firmware and hardware versions on the performance diagnostic overlay.
* Predefined TMS9918A, V9938 and GREY palettes in the configurator.
* PICO9918 support in [JS99'er](https://js99er.visrealm.au).

### Changed

* Automatic diagnostic overlays now disappear once the host enables the display.
* TEXT80 rendering performance improvements.
* CPU to VDP interface reworked with software debounce and corrected delays.

### Fixed

* Position-based attributes on the T1 layer with multiple pages.
* Sprite Y-flip off by one row.
* ECM sprites using base palette 0.
* v0.3 hardware detection.

## v1.0.2 - 2025-10-06

### Added

* SG-1000 and SC-3000 configurator builds.
* macOS build support, and GitHub Actions building every firmware and configurator target.

### Changed

* The Pi Pico SDK boot performance patch is applied automatically.
* Configurator builds moved to CMake, with automatic build tool configuration.

### Fixed

* VRAM read and write 16 KB rollover, which fixes ColecoVision Konami Ping Pong.
* CPU interface read performance, which fixes ColecoVision Buck Rogers Super Game screen corruption.

## v1.0.1 - 2025-05-04

First beta of the unified firmware and software tools, and the release that made the PICO9918
configurable from the machine it is fitted to.

### Added

* Firmware updates over software, from a configurator ROM running on the host.
* Configuration changes over software: scanlines, maximum sprites, core clock speed, diagnostic
  overlays and default palette.
* F18A compatibility mode, included by default.
* Configurator releases for the TI-99/4A, ColecoVision and MSX.
* Hardware autodetection, adapting to v0.3, v0.4 and v1.0+ boards automatically.

## v0.4.4 - 2025-03-30

### Fixed

* Write PIO timing on the CreatiVision, and potentially other machines.

## v0.4.3 - 2024-10-19

### Added

* SCART RGBs builds: NTSC 480i @ 60 Hz and PAL 576i @ 50 Hz.

### Fixed

* v0.3 board configuration not carried through to the build.

### Reverted

* The faster TMS read PIO, after problems on MSX machines.

## v0.4.2 - 2024-10-09

### Added

* More than four sprites per scanline, enabled by default.
* Binary info.

### Changed

* Updated to Pico SDK 2.0.0.
* Removed the explicit TMS to CPU interface PIO delays.

### Fixed

* 80-column mode fixes.

## v0.4.1-f18a-preview1 - 2024-10-09

Pre-release. First public F18A support. Not every combination of display mode and feature was
implemented at this point.

### Added

* Enhanced colour mode (ECM) tiles in Graphics I mode, and ECM sprites in all display modes.
* Second tile layer in 80-column text and Graphics I modes.
* Bitmap layer.
* Position-based attributes for 80-column text and Graphics I modes.
* TMS9900 GPU core.

## v0.4.1 - 2024-08-21

### Fixed

* Status register responsiveness.
* VGA scale multiplier.

## v0.4.0 - 2024-08-04

First release for the integrated v0.4 board, with binaries for both the v0.3 and v0.4 boards.

## v0.3.1 - 2024-07-12

### Changed

* Moved the VDP to CPU interface from GPIO interrupts to PIO. The whole design still rests on this.
* Reduced the binary to about 26 KB, with many performance improvements.

## v0.3 - 2024-06-25

First release. Compatible with the [v0.3 board](pcb/v0.3), which piggy-backs an external Pi Pico.
