#!/usr/bin/env sh
#
# Project: pico9918-core
#
# The CI jobs' actual commands, one subcommand each.
#
# Copyright (c) 2026 Troy Schrapel
#
# This code is licensed under the MIT license
#
# https://github.com/visrealm/pico9918-core
#
# The workflow files are thin on purpose: this repository is published from the
# firmware repository, where the same jobs run from a root-level workflow, and
# two copies of the commands would drift. Paths resolve against this script, so
# it behaves the same whether the library is the repository root or a directory
# inside one.
#
# Usage: tools/ci.sh <goldens|suite|pixels|gpu|gpucore|v9938|sms|debug|warnings|comments|doxygen|package|multi|tms9918|chip|python>
#
#   goldens   the 18 committed frames, byte-exact
#   suite     111 scenes, seven properties and two GPU programs, both line widths
#   pixels    both palette LUT layouts and the scanline geometry, both line widths
#   gpu       the library-paced GPU, and the arming write it runs a program on
#   gpucore   the GPU's TMS9900, instruction by instruction, on the portable core
#   sms       the SMS base: ports, Mode 4 and its interrupt, with the V9938 and alone
#   debug     the debugger map, span access, registers and GPU controls
#   warnings  -Wall -Wextra -Werror
#   comments  in a function body: one line, a table or a tag, and a blank line above
#   doxygen   the docs build, and what it still reports
#   package   install static and shared packages, then find_package and run both
#   multi     the library and the consumer, instance threaded through every signature
#   tms9918   the runtime TMS9918A personality against a locked F18A frame
#   chip      every runtime chip personality, both calling conventions and line widths,
#             and the version each splash shows
#   python    the Python module against an installed library, and what it renders
#
# Most jobs use the firmware's single-instance calling convention. `multi`, part of
# `chip`, and `python` deliberately use the normal host convention instead.
#
# CI_GENERATOR selects a generator (default: CMake's own choice) and CI_CONFIG
# the configuration. Both generator families work: a single-config one ignores
# --config, a multi-config one needs it and puts its artifacts one directory
# deeper, so nothing below assumes an output path.

set -eu

# LIBROOT, not LIB: vcvars exports LIB as the MSVC linker's search path, and
# assigning to a name already in the environment keeps it exported - so a
# variable called LIB here reached cl.exe and the compiler test failed with
# "cannot open file 'kernel32.lib'". Nothing outside an MSVC build would ever
# have shown it.
LIBROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${CI_BUILD_DIR:-$LIBROOT/build-ci}
CMAKE=${CMAKE:-cmake}
CONFIG=${CI_CONFIG:-Release}

# Which public calling convention configure() selects. Only multi() changes it.
INSTANCE=1

PY=${PYTHON:-}
if [ -z "$PY" ]; then
  if command -v python3 > /dev/null 2>&1; then PY=python3; else PY=python; fi
fi

# Pin the interpreter CMake uses instead of letting find_package(Python3) take
# whichever it meets first: on a Windows runner the MSYS2 shell has the hosted
# tool cache's python ahead of mingw64's on PATH, so which one a job runs and
# which one CMake finds are two different answers. cygpath because CMake wants a
# native path, and it only exists where that distinction does.
PY_PATH=$(command -v "$PY")
if command -v cygpath > /dev/null 2>&1; then
  PY_PATH=$(cygpath -m "$PY_PATH")
fi

configure() {
  dir=$1
  src=$2
  shift 2
  rm -rf "$dir"
  if [ -n "${CI_GENERATOR:-}" ]; then
    $CMAKE -S "$src" -B "$dir" -G "$CI_GENERATOR" -DCMAKE_BUILD_TYPE="$CONFIG" \
      -DPython3_EXECUTABLE="$PY_PATH" \
      -DPICO9918_SINGLE_INSTANCE=$INSTANCE ${CI_CMAKE_ARGS:-} "$@"
  else
    $CMAKE -S "$src" -B "$dir" -DCMAKE_BUILD_TYPE="$CONFIG" \
      -DPython3_EXECUTABLE="$PY_PATH" \
      -DPICO9918_SINGLE_INSTANCE=$INSTANCE ${CI_CMAKE_ARGS:-} "$@"
  fi
}

build() {
  $CMAKE --build "$1" --config "$CONFIG" --parallel
}

# The one artifact of its name, wherever the generator put it.
findExe() {
  found=$(find "$1" -name "$2" -type f 2>/dev/null | head -1)
  [ -n "$found" ] || found=$(find "$1" -name "$2.exe" -type f 2>/dev/null | head -1)
  [ -n "$found" ] || { echo "ci.sh: no $2 under $1" >&2; exit 1; }
  echo "$found"
}

goldens() {
  # TRAP: the overlay golden draws the splash, so a stage would put its badge in the capture
  configure "$OUT" "$LIBROOT" -DPICO9918_GOLDEN=ON -DPICO9918_TEXT80_8BPP=OFF \
    -DPICO9918_PRERELEASE= -DCMAKE_C_FLAGS=-O2
  build "$OUT"
  "$(findExe "$OUT" golden_runner)"
}

# The goldens are keyed on the width of the line that produced them, so the two
# tiers are two builds - the 256-byte line every mode renders, then the 8bpp
# 80-column one. A single build proves only half the renderer.
tier() {
  dir=$OUT/suite-$1
  shift
  configure "$dir" "$LIBROOT/test/suite/shim" -DCMAKE_C_FLAGS=-O2 "$@"
  build "$dir"
  # -m from test/, so the suite package is found the one way it is meant to be
  LIVE9918_SHIM=$(findExe "$dir" live_shim) sh -c 'cd "$1" && exec "$2" -m suite.run' _ "$LIBROOT/test" "$PY"
}

suite() {
  tier default
  tier w512 -DLIVE_DESKTOP_TEXT80_8BPP=ON
}

# Both LUT layouts and the geometry a host reads them back through, at both line
# widths for the same reason the suite runs two tiers.
pixels() {
  for width in OFF ON; do
    dir=$OUT/pixel-$width
    configure "$dir" "$LIBROOT" -DPICO9918_PIXEL_TEST=ON -DPICO9918_TEXT80_8BPP=$width \
              -DCMAKE_C_FLAGS=-O2
    build "$dir"
    "$(findExe "$dir" pixel_test)"
  done
}

# The settings block: what a stored one is swept against is this build's own version.
config() {
  for pre in "" beta1; do
    configure "$OUT-config$pre" "$LIBROOT" -DPICO9918_CONFIG_TEST=ON -DPICO9918_PRERELEASE=$pre -DCMAKE_C_FLAGS=-O2
    build "$OUT-config$pre"
    "$(findExe "$OUT-config$pre" config_test)"
  done
}

# The GPU rate: an armed program has to have run before the arming write returns.
gpu() {
  configure "$OUT-gpu" "$LIBROOT" -DPICO9918_GPU_TEST=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT-gpu"
  "$(findExe "$OUT-gpu" gpu_test)"
}

# The debugger surface: the published map, and the span read over it.
debug() {
  configure "$OUT-debug" "$LIBROOT" -DPICO9918_DEBUG_TEST=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT-debug"
  "$(findExe "$OUT-debug" debug_test)"
}

# The GPU's instruction set. Named for the core rather than the chip, because a job
# called tms9900 beside the tms9918 one would be one digit from an unrelated thing.
gpucore() {
  configure "$OUT-gpucore" "$LIBROOT" -DPICO9918_TMS9900_TEST=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT-gpucore"
  "$(findExe "$OUT-gpucore" tms9900_test)"
}

v9938() {
  configure "$OUT-v9938" "$LIBROOT" -DPICO9918_V9938_BASE=ON -DPICO9918_V9938CMD_TEST=ON \
    -DPICO9918_V9938SPR_TEST=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT-v9938"
  "$(findExe "$OUT-v9938" v9938cmd_test)"
  "$(findExe "$OUT-v9938" v9938spr_test)"

  # the RP2040's image V: the V9938 without the V9958's additions
  configure "$OUT-v9938-only" "$LIBROOT" -DPICO9918_V9938_BASE=ON -DPICO9918_V9958_BASE=OFF \
    -DPICO9918_V9938CMD_TEST=ON -DPICO9918_V9938SPR_TEST=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT-v9938-only"
  "$(findExe "$OUT-v9938-only" v9938cmd_test)"
  "$(findExe "$OUT-v9938-only" v9938spr_test)"
}

# The SMS base beside the V9938, as a board has it, and alone.
sms() {
  configure "$OUT-sms" "$LIBROOT" -DPICO9918_V9938_BASE=ON -DPICO9918_SMS_BASE=ON -DPICO9918_SMS_TEST=ON
  build "$OUT-sms"
  "$(findExe "$OUT-sms" sms_test)"
  configure "$OUT-smsonly" "$LIBROOT" -DPICO9918_SMS_BASE=ON -DPICO9918_SMS_TEST=ON
  build "$OUT-smsonly"
  "$(findExe "$OUT-smsonly" sms_test)"
}

# Keep the debug API explicit here even though it is now the host default: this job owns
# the warning gate for that translation unit if the default changes again.
warnings() {
  "$PY" "$LIBROOT/tools/align_check.py" "$LIBROOT"
  configure "$OUT" "$LIBROOT" -DPICO9918_WERROR=ON -DPICO9918_DEBUG_API=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT"
  echo "no warnings"
}

# Comment discipline, as a gate rather than a habit. See tools/comment_check.py for the
# two rules and what each of them exempts. The blank-line half is here because
# clang-format cannot express it: the only blank lines it inserts are around C++ access
# specifiers and between definition blocks.
comments() {
  "$PY" "$LIBROOT/tools/comment_check.py" "$LIBROOT"
}

docs() {
  # A configure, because the Doxyfile is generated: the version in it comes from
  # project(), so that a bump has one place to happen rather than two that can drift.
  configure "$OUT" "$LIBROOT"
  cd "$LIBROOT"
  doxygen "$OUT/Doxyfile" 2> "$OUT/doxygen.log" || { cat "$OUT/doxygen.log"; exit 1; }
  # A count, not a gate. Every warning is an undocumented member: EXTRACT_ALL is
  # off so that the count means something, and a gap is one to fill rather than
  # noise to silence. A doc *error* is different - there should be none.
  #
  # Split, because the two halves are not the same job. A gap in a header a
  # consumer includes is a hole in the published API reference and should be zero.
  # The rest are implementation statics and harness internals - real gaps, but
  # filling them per member would fight this codebase's comment discipline, so
  # they are a backlog rather than a target.
  total=$(grep -c 'warning:' "$OUT/doxygen.log" || true)
  public=$(grep -cE 'of file (pico9918|pico9918_util|pico9918_config|pico9918_frame|pico9918_debug|gpu|diag|splash)\.h' \
    "$OUT/doxygen.log" || true)
  echo "doxygen: $total undocumented member(s), $public in a header a consumer includes"
  # doc/code is what the Pages job uploads, and it is never committed - a
  # regeneration must not arrive as a thousand-file diff.
  [ -f doc/code/index.html ] || { echo "ci.sh: doxygen wrote no doc/code" >&2; exit 1; }
}

packageVariant() {
  variant=$1
  shared=$2
  variantBuild=$OUT/$variant-lib
  variantStage=$OUT/$variant-stage
  variantConsumer=$OUT/$variant-consumer

  # Cleared, not added to: a header the install forgot is invisible if the previous
  # run's copy is still sitting there.
  rm -rf "$variantStage"
  configure "$variantBuild" "$LIBROOT" "-DCMAKE_INSTALL_PREFIX=$variantStage" \
    -DBUILD_SHARED_LIBS=$shared "-DPICO9918_PRERELEASE=${PICO9918_PRERELEASE:-}"
  build "$variantBuild"
  $CMAKE --install "$variantBuild" --config "$CONFIG"

  # The part that actually proves the export: a separate project, finding the
  # installed package rather than the build tree.
  configure "$variantConsumer" "$LIBROOT/test/package" \
    "-DCMAKE_PREFIX_PATH=$variantStage" -DPICO9918_EXPECT_SHARED=$shared
  build "$variantConsumer"
  # Windows finds the installed DLL in bin; ELF and Mach-O use lib. Build-tree
  # RPATH normally covers the latter two, but setting the loader paths here makes
  # this a test of the install tree rather than of a generator's RPATH policy.
  PATH="$variantStage/bin:$PATH" \
    LD_LIBRARY_PATH="$variantStage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    DYLD_LIBRARY_PATH="$variantStage/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}" \
    "$(findExe "$variantConsumer" consumer)"
  PATH="$variantStage/bin:$PATH" \
    LD_LIBRARY_PATH="$variantStage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    DYLD_LIBRARY_PATH="$variantStage/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}" \
    "$(findExe "$variantConsumer" consumer_cpp)"

  (cd "$variantBuild" && cpack -C "$CONFIG")
  cp "$variantBuild"/pico9918-core-* "$packages/"
}

package() {
  packages=$OUT/packages
  rm -rf "$packages"
  mkdir -p "$packages"

  packageVariant static OFF

  # No build system in the path at all, so nothing but the generated header can say
  # which instance ABI the archive was compiled for. See test/package/bare.c.
  bare=$OUT/bare
  staticStage=$OUT/static-stage
  rm -rf "$bare"
  mkdir -p "$bare"
  # cl's flags in the dash form, not the slash form: MSYS rewrites a leading slash as a
  # path, so /nologo reached the compiler as C:/Program Files/Git/nologo. -MD because
  # cl on its own defaults to the static CRT while CMake built the archive against the
  # dynamic one, and that mismatch is an unresolved __imp_ import, not a warning.
  if command -v cl > /dev/null 2>&1; then
    (cd "$bare" && cl -nologo -std:c11 -MD -DPICO9918_STATIC "-I$staticStage/include/pico9918" \
      "$LIBROOT/test/package/bare.c" "$staticStage/lib/pico9918_core.lib" -Fe:bare.exe)
    "$bare/bare.exe"
  else
    ${CC:-cc} -std=c11 -DPICO9918_STATIC "-I$staticStage/include/pico9918" \
      "$LIBROOT/test/package/bare.c" "$staticStage/lib/libpico9918_core.a" -o "$bare/bare"
    "$bare/bare"
  fi

  packageVariant shared ON
  ls -l "$packages"/pico9918-core-*
}

# The instance reaches every emitter as an argument instead of resolving to a
# link-time constant, so this is the only build where a call site that forgot to
# pass it is a compile error rather than silently reading the one global. That is
# what keeps the plumbing honest, and it is what a consumer holding two VDPs
# compiles against.
#
# One runner: a missing argument is the same error under every compiler, and
# everything portability-shaped is already covered by the matrix legs above.
multi() {
  INSTANCE=0
  # Both line widths: the 8bpp 80-column tier compiles call sites the 256-byte
  # line never reaches.
  configure "$OUT/multi" "$LIBROOT" -DPICO9918_WERROR=ON \
    -DPICO9918_TEXT80_8BPP=OFF -DCMAKE_C_FLAGS=-O2
  build "$OUT/multi"
  configure "$OUT/multi-w512" "$LIBROOT" -DPICO9918_WERROR=ON \
    -DPICO9918_TEXT80_8BPP=ON -DCMAKE_C_FLAGS=-O2
  build "$OUT/multi-w512"

  # And it has to run, not only link: the consumer creates two instances, gives
  # them different backdrops and checks the two lines differ.
  stage=$OUT/multi-stage
  configure "$OUT/multi-lib" "$LIBROOT" "-DCMAKE_INSTALL_PREFIX=$stage"
  build "$OUT/multi-lib"
  $CMAKE --install "$OUT/multi-lib" --config "$CONFIG"
  configure "$OUT/multi-consumer" "$LIBROOT/test/package" "-DCMAKE_PREFIX_PATH=$stage"
  build "$OUT/multi-consumer"
  "$(findExe "$OUT/multi-consumer" consumer)"
}

# A base personality and a locked enhanced one share the TMS9918A renderer. Compare
# frames from the same archive so the runtime feature gates, not two build modes, are
# what this checks.
tms9918() {
  dir=$OUT/tms9918
  configure "$dir" "$LIBROOT" -DPICO9918_RUNTIME_CHIP=ON -DPICO9918_WERROR=ON \
    -DPICO9918_EXAMPLES=ON -DPICO9918_TEXT80_8BPP=OFF -DCMAKE_C_FLAGS=-O2
  build "$dir"
  renderer=$(findExe "$dir" render_frame)
  "$renderer" "$OUT/frame-f18a.ppm" f18a
  "$renderer" "$OUT/frame-tms9918a.ppm" tms9918a
  cmp "$OUT/frame-f18a.ppm" "$OUT/frame-tms9918a.ppm"
  echo "the TMS9918A personality renders the locked frame exactly as the F18A does"
}

# The Python module, built against an INSTALLED library rather than the build tree -
# the way anyone outside this repository would build it, so a missing export shows up
# here rather than in a bug report. Multi-instance, because one class per VDP is the
# whole point of a binding and the module refuses to compile the other way.
# Not named `python`: PY falls back to the bare `python` above, and a shell function of
# that name is what `command -v "$PY"` finds and what every "$PY" here would then run.
# Both instance modes, because the switch adds instance fields and that is where the two
# differ, and then the consumer: the choice travels in the generated header, so the
# thing worth proving is that a separate project picks it up and gets the entry points.
splashCheck() {
  "$PY" "$LIBROOT/tools/splashcheck.py" "$1/src/overlay/$2.c" "$LIBROOT/src/overlay/res/$3.png" \
    "$LIBROOT/src/overlay/res/splash_font.png" "$LIBROOT/CMakeLists.txt"
}

chip() {
  configure "$OUT/chip" "$LIBROOT" -DPICO9918_RUNTIME_CHIP=ON -DPICO9918_WERROR=ON \
    -DPICO9918_TEXT80_8BPP=OFF -DCMAKE_C_FLAGS=-O2
  build "$OUT/chip"
  splashCheck "$OUT/chip" bmp_splash splash
  splashCheck "$OUT/chip" bmp_splash_pro splash_pro

  INSTANCE=0
  stage=$OUT/chip-stage
  configure "$OUT/chip-lib" "$LIBROOT" -DPICO9918_RUNTIME_CHIP=ON -DPICO9918_WERROR=ON \
    -DPICO9918_TEXT80_8BPP=OFF -DCMAKE_C_FLAGS=-O2 "-DCMAKE_INSTALL_PREFIX=$stage"
  build "$OUT/chip-lib"
  $CMAKE --install "$OUT/chip-lib" --config "$CONFIG"
  configure "$OUT/chip-consumer" "$LIBROOT/test/package" "-DCMAKE_PREFIX_PATH=$stage"
  build "$OUT/chip-consumer"
  "$(findExe "$OUT/chip-consumer" consumer)"

  # Again with the wide line, which is the only build whose ceiling is the PRO tier. Without
  # it every PICO9918_CHIP_PICO9918_PRO request clamps and the tier is never actually entered.
  stage=$OUT/chip8-stage
  configure "$OUT/chip8-lib" "$LIBROOT" -DPICO9918_RUNTIME_CHIP=ON -DPICO9918_TEXT80_8BPP=ON \
    -DPICO9918_WERROR=ON -DCMAKE_C_FLAGS=-O2 "-DCMAKE_INSTALL_PREFIX=$stage"
  build "$OUT/chip8-lib"
  $CMAKE --install "$OUT/chip8-lib" --config "$CONFIG"
  configure "$OUT/chip8-consumer" "$LIBROOT/test/package" "-DCMAKE_PREFIX_PATH=$stage"
  build "$OUT/chip8-consumer"
  "$(findExe "$OUT/chip8-consumer" consumer)"
}

pythonModule() {
  INSTANCE=0
  stage=$OUT/py-stage
  # a static archive that ends up inside a shared module has to be position-independent
  configure "$OUT/py-lib" "$LIBROOT" "-DCMAKE_INSTALL_PREFIX=$stage" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
  build "$OUT/py-lib"
  $CMAKE --install "$OUT/py-lib" --config "$CONFIG"

  configure "$OUT/py" "$LIBROOT/bindings/python" "-DCMAKE_PREFIX_PATH=$stage"
  build "$OUT/py"

  module=$(find "$OUT/py" \( -name 'pico9918*.so' -o -name 'pico9918*.pyd' \) -type f | head -1)
  [ -n "$module" ] || { echo "ci.sh: no pico9918 module under $OUT/py" >&2; exit 1; }
  dir=$(dirname "$module")
  if command -v cygpath > /dev/null 2>&1; then dir=$(cygpath -m "$dir"); fi
  # This is the only job that allocates an instance rather than taking the static one, so
  # it is where a field read before it is written shows up - but only against a heap that
  # is not already zero. glibc fills one on request; every other allocator ignores this.
  MALLOC_PERTURB_=170 PYTHONPATH=$dir "$PY" "$LIBROOT/bindings/python/test.py"
}

case ${1:-} in
goldens) goldens ;;
suite) suite ;;
pixels) pixels ;;
config) config ;;
gpu) gpu ;;
gpucore) gpucore ;;
v9938) v9938 ;;
sms) sms ;;
debug) debug ;;
warnings) warnings ;;
comments) comments ;;
doxygen) docs ;;
package) package ;;
multi) multi ;;
tms9918) tms9918 ;;
chip) chip ;;
python) pythonModule ;;
*)
  echo "usage: tools/ci.sh <goldens|suite|pixels|config|gpu|gpucore|v9938|sms|debug|warnings|comments|doxygen|package|multi|tms9918|chip|python>" >&2
  exit 2
  ;;
esac
