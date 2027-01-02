cmake_minimum_required(VERSION 3.22)


set(LIBRARY pico9918_core)

set(CMAKE_C_STANDARD 11)

option(PICO9918_GOLDEN "Build the desktop golden-frame regression harness" OFF)

# Set by any target that compares committed bytes - the goldens and the live
# harness both do - so codegen cannot vary with the machine that ran the build.
option(PICO9918_PORTABLE_CODEGEN "Machine-independent codegen" OFF)

# -Wall -Wextra -Werror. A CI gate rather than a default: a compiler upgrade must
# never break a consumer's build of a released library.
option(PICO9918_WERROR "Treat compiler warnings as errors" OFF)
if (PICO9918_GOLDEN)
  set(PICO9918_PORTABLE_CODEGEN ON)
endif()

# 80-column text at eight bits a pixel: the tile palette select, ECM, the bitmap layer
# and the shared composite there, none of which four bits a pixel can represent. It
# doubles the line to 512 bytes, so it changes a size the public header publishes and
# has to reach consumers. The firmware sets it from the board.
option(PICO9918_TEXT80_8BPP "80-column text at 8bpp: ECM, palette select and bitmap layer in T80" ON)

# Splash overlay. OFF (the default) still generates the splash asset; ON drops
# both the asset and its render path, so the image costs nothing in flash.
option(PICO9918_NO_SPLASH "Omit the splash overlay and its image asset" OFF)

set(PICO9918_PRERELEASE "alpha4" CACHE STRING "Pre-release stage and number: alphaN, betaN or rcN, N 1-31. Empty for a final release")

# Which chip an instance answers as, chosen per instance at runtime rather than by
# the library build: a TMS9918, TMS9918A, F18A, PICO9918 or PICO9918 PRO. This is
# what a host normally wants. The firmware turns it off: every gate then folds to a
# constant, the instance carries no extra field and the entry points are not built.
option(PICO9918_RUNTIME_CHIP "Select the chip personality at runtime" ON)

# Diagnostics overlay: optional GPU-frames row. The count is host-pushed, so the
# row and the setter that feeds it appear together or not at all.
option(PICO9918_DIAG_GPU_FRAME_COUNTER "Include the diag GPU-frames row" OFF)

option(PICO9918_V9938_BASE "V9938 base: 128KB VRAM, the F18A state outside it, the GPU paged" OFF)

option(PICO9918_SMS_BASE "Sega Master System base: the 315-5246's Mode 4" OFF)

# The V9958's additions to the V9938 base. Nothing without it. The firmware sets it from the board.
option(PICO9918_V9958_BASE "V9958 base: horizontal scroll, commands in every mode and YJK, on the V9938 base" ON)

# Span and map access for a debugger's memory pane. It is part of the normal host
# surface; the firmware turns it off because a board has no one to show it to.
option(PICO9918_DEBUG_API "Debugger memory, register and GPU access" ON)

# The tests for it, which cannot mean anything without it - so they imply the option
# rather than being a second thing to remember. Here rather than beside the other test
# options because src/ reads PICO9918_DEBUG_API when it builds the source list.
option(PICO9918_DEBUG_TEST "Build the debugger surface test" OFF)
option(PICO9918_GPU_TEST "Build the library-paced GPU test" OFF)
if (PICO9918_DEBUG_TEST OR PICO9918_GPU_TEST)
  set(PICO9918_DEBUG_API ON)
endif()

# Render-time layer suppression for a host's Layers menu. Its own option rather than part
# of PICO9918_DEBUG_API because it is the one debugger feature that adds an instance
# field, and that option's whole argument for being a link error instead of silent
# corruption is that it does not. The firmware turns this off beside it.
option(PICO9918_LAYER_MASK "Render-time layer suppression for a debugger" ON)
if (PICO9918_LAYER_MASK)
  set(PICO9918_DEBUG_API ON)
endif()

# A breakpoint callback on the instance, for a host that lets the library pace the GPU.
# Separate for the same reason as the option above: it adds instance fields, where the
# rest of PICO9918_DEBUG_API adds only entry points. The firmware turns it off beside it.
option(PICO9918_STEP_CALLBACK "Instance-armed GPU breakpoint callback" ON)
if (PICO9918_STEP_CALLBACK)
  set(PICO9918_DEBUG_API ON)
endif()

# The splash artwork, relative to src/overlay/, which the build stamps with the
# version. The host selects the board-appropriate image; the generator emits the
# canonical `splash*` symbols either way, so no consuming TU needs a per-board #ifdef.
if(NOT DEFINED PICO9918_SPLASH_IMAGE)
  set(PICO9918_SPLASH_IMAGE res/splash.png)
endif()

# The library's version, and what `find_package(pico9918_core 1.3)` matches. Kept
# in step with the firmware release it is generated from - the firmware's root
# CMakeLists checks the two agree.
project(pico9918_core VERSION 2.0.0 LANGUAGES C)

# Set by a parent generating this library from the same release. Checked here because
# project() sets pico9918_core_VERSION in this scope only: a parent reads an empty
# string, while its own variables reach us wherever in the tree it adds us from.
if(DEFINED PICO9918_CORE_EXPECTED_VER
   AND NOT PROJECT_VERSION VERSION_EQUAL PICO9918_CORE_EXPECTED_VER)
  message(WARNING "core/CMakeLists.txt says ${PROJECT_VERSION}, the parent is "
                  "${PICO9918_CORE_EXPECTED_VER} - bump the library's project() version too")
endif()

# A top-level desktop build offers CMake's standard static/shared choice. Do not
# introduce the cache option into a parent that vendors us: if it has a policy, its
# BUILD_SHARED_LIBS value is still honoured by src/CMakeLists.txt.
if(PROJECT_IS_TOP_LEVEL)
  option(BUILD_SHARED_LIBS "Build pico9918-core as a shared library" OFF)
endif()

#set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/)

if(MSVC)
  add_compile_options(/W4 /WX)
  # /W4 asks for diagnostics the GCC build is not asked for either. Each of
  # these is off there too, so the library is not written to satisfy it:
  #   4244 4245  narrowing and sign conversions     -Wconversion -Wsign-conversion
  #   4459 4456  a local hiding a global or a local -Wshadow
  #   4100       unreferenced formal parameter      -Wunused-parameter
  #   4018       signed/unsigned comparison         -Wsign-compare
  #   4146       unary minus on an unsigned type    the deliberate 0/~0 mask idiom
  #   4324       padding added for an alignment specifier, which is the point of it
  #   4127       a constant condition, which is how a build folds a feature away:
  #              TEXT80_WIDE_ROW without the tier, PICO9918_UNLOCKED without the F18A
  add_compile_options(/wd4244 /wd4245 /wd4459 /wd4456 /wd4100 /wd4018 /wd4146 /wd4324
                      /wd4127)
  # strncpy, in the diagnostics overlay
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

  # The same rule as the GCC side below, and for the same reason: a build whose
  # output is compared byte-for-byte cannot take machine-specific codegen. The
  # optimisation level is CMAKE_BUILD_TYPE's to choose - pinning /Ox here fought
  # it, and Debug's /RTC1 is rejected outright alongside it.
  if (NOT PICO9918_PORTABLE_CODEGEN)
    add_compile_options(/arch:AVX2)
  endif()
else()
  # Four families are excused, each with existing instances and a reason:
  #   unused-parameter      the cloned emitters share one signature, and a clone
  #                         that folds a parameter away still has to take it
  #   sign-compare          index arithmetic against unsigned bounds
  #   implicit-fallthrough  the mode dispatch falls through on purpose
  #   switch                naming TMS_MODE_COUNT in that dispatch grows the jump
  #                         table for a value the mode decode cannot produce
  # Anything outside them is new, and breaks the build.
  if (PICO9918_WERROR)
    add_compile_options(-Wall -Wextra -Wpedantic -Werror
                        -Wno-unused-parameter -Wno-sign-compare
                        -Wno-implicit-fallthrough -Wno-switch)
  endif()

  # A build whose output is compared byte-for-byte across machines cannot take
  # this: the capture and the verification are not the same CPU.
  if (UNIX AND NOT CMAKE_CROSSCOMPILING AND NOT PICO9918_PORTABLE_CODEGEN)
    add_compile_options(-march=native)
  endif()
endif()

# goldenClock.h replaces the library's one wall-clock read with a deterministic
# counter, through the documented host-override mechanism. It must reach the
# LIBRARY's TUs, not just the harness: the clock is read inside diag.c and
# pico9918.c, so a harness-only define would change nothing.
#
# The pixel policy is NOT overridden here. One policy ships and it is the platform
# default on both platforms, so the goldens pin the surface a device produces by
# pinning the default itself - guarded against drift from platform/pico in
# test/golden/CMakeLists.txt, and against a width change by golden.c's asserts.
if (PICO9918_GOLDEN)
  if (MSVC)
    add_compile_options("/FI${CMAKE_CURRENT_SOURCE_DIR}/test/golden/goldenClock.h")
    add_compile_options("/FI${CMAKE_CURRENT_SOURCE_DIR}/test/golden/goldenHostOps.h")
  else()
    add_compile_options("SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/test/golden/goldenClock.h")
    add_compile_options("SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/test/golden/goldenHostOps.h")
  endif()
endif()

#include(CTest)

add_subdirectory(src)

if (PICO9918_GOLDEN)
  add_subdirectory(test/golden)
endif()

# The palette LUT's two layouts and the scanline geometry a host reads them back
# through. Runs at either line width - build it with PICO9918_TEXT80_8BPP=ON for
# the wide row, which is the half nothing else covers.
option(PICO9918_PIXEL_TEST "Build the post-palette pixel-path test" OFF)
if (PICO9918_PIXEL_TEST)
  add_subdirectory(test/pixel)
endif()

# The settings block's validation, defaults and per-version migration. The migration is
# driven by this library's own descriptor table, so only a test built against it can say
# whether a stored block is swept correctly.
option(PICO9918_CONFIG_TEST "Build the config validation and migration test" OFF)
if (PICO9918_CONFIG_TEST)
  add_subdirectory(test/config)
endif()

# The V9938 command engine, driven through the host ports. Meaningless without the base.
option(PICO9918_V9938CMD_TEST "Build the V9938 command engine test" OFF)
if (PICO9918_V9938CMD_TEST AND PICO9918_V9938_BASE)
  add_subdirectory(test/v9938cmd)
endif()

# V9938 sprite modes 1 and 2, driven through the host ports. Meaningless without the base.
option(PICO9918_V9938SPR_TEST "Build the V9938 sprite test" OFF)
if (PICO9918_V9938SPR_TEST AND PICO9918_V9938_BASE)
  add_subdirectory(test/v9938spr)
endif()

# The SMS base, driven through the host ports. Meaningless without the base.
option(PICO9918_SMS_TEST "Build the SMS base test" OFF)
if (PICO9918_SMS_TEST AND PICO9918_SMS_BASE)
  add_subdirectory(test/sms)
endif()

# The GPU rate the library paces itself from, and the arming write it runs a program on.
if (PICO9918_GPU_TEST)
  add_subdirectory(test/gpu)
endif()

# The debugger surface.
if (PICO9918_DEBUG_TEST)
  add_subdirectory(test/debug)
endif()

# The TMS9900 the GPU is, instruction by instruction. A board cross-checks its assembly
# core against the portable one and adds test/tms9900 from the firmware's own test/, so
# this option is the host's: with no assembly core to compare against, the same cases
# become the portable core's test - and the portable core is what a host ships.
option(PICO9918_TMS9900_TEST "Build the TMS9900 instruction tests" OFF)
if (PICO9918_TMS9900_TEST)
  add_subdirectory(test/tms9900)
endif()

# The examples build against pico9918::core the way a consumer does, so they are
# also a check that the alias and the public headers are enough on their own.
# Off by default: a host that vendors the library wants the library, not its
# example programs.
option(PICO9918_EXAMPLES "Build the example programs" OFF)
if (PICO9918_EXAMPLES)
  add_subdirectory(examples)
endif()

# The Python module. Off by default; the archive it links into a shared module has to
# be position-independent, which nothing else here needs.
option(PICO9918_PYTHON_BINDING "Build the Python module" OFF)
if (PICO9918_PYTHON_BINDING)
  set_property(TARGET pico9918_core PROPERTY POSITION_INDEPENDENT_CODE ON)
  add_subdirectory(bindings/python)
endif()

# The Doxyfile is generated so that PROJECT_NUMBER comes from project() above and a
# version bump has one place to happen. Unconditional: the docs are built by a CI job
# that has no reason to configure doxygen itself, and a template is cheap.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile.in ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile @ONLY)

# API docs: `cmake --build <dir> --target docs`. Optional - the target only
# exists when doxygen is installed and this is the top-level project, since a
# host that adds the library as a subdirectory has its own docs target.
if (PROJECT_IS_TOP_LEVEL)
  find_package(Doxygen QUIET)
  if (DOXYGEN_FOUND)
    # Doxygen resolves its paths against the working directory, which is why this runs
    # from the library root rather than from the build tree the Doxyfile sits in.
    add_custom_target(docs
      COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_BINARY_DIR}/Doxyfile
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      COMMENT "Generating API documentation into doc/code"
      VERBATIM)
  endif()
endif()

# Source and binary archives over the install tree: `cpack -G TGZ` /  `-G ZIP`
# from the build directory. Top-level only - the firmware packages its own UF2.
if (PROJECT_IS_TOP_LEVEL AND NOT PICO9918_PICO_BUILD)
  set(CPACK_PACKAGE_NAME pico9918-core)
  set(CPACK_PACKAGE_VENDOR visrealm)
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
      "TMS9918A / F18A video display processor emulation in C")
  set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
  set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE)
  set(CPACK_GENERATOR TGZ ZIP)
  # The archive carries a compiled library, so it is per-platform, not portable.
  if(PICO9918_PRERELEASE STREQUAL "")
    set(PICO9918_PRERELEASE_SUFFIX "")
  else()
    set(PICO9918_PRERELEASE_SUFFIX "-${PICO9918_PRERELEASE}")
  endif()
  if(BUILD_SHARED_LIBS)
    set(PICO9918_CPACK_LINKAGE_SUFFIX "-shared")
  else()
    set(PICO9918_CPACK_LINKAGE_SUFFIX "")
  endif()
  # TRAP: MinGW and MSVC both report Windows-AMD64, and a release merges every leg's archives.
  if(MSVC)
    string(PREPEND PICO9918_CPACK_LINKAGE_SUFFIX "-msvc")
  endif()
  set(CPACK_PACKAGE_FILE_NAME
      "pico9918-core-${PROJECT_VERSION}${PICO9918_PRERELEASE_SUFFIX}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}${PICO9918_CPACK_LINKAGE_SUFFIX}")
  include(CPack)
endif()
