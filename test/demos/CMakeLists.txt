# The V9958 demos' desktop player (no Pico SDK).
#
#   cmake -S test/demos -B build-demos -G Ninja -DCMAKE_C_FLAGS=-O2
#   cmake --build build-demos
#
# -O2 or higher is required: the impl headers are static-inline and an unoptimized
# build emits calls it never defines.
cmake_minimum_required(VERSION 3.13)
project(pico9918_demos C)

set(CMAKE_C_STANDARD 99)

set(PICO9918_SINGLE_INSTANCE 1 CACHE STRING "" FORCE)
set(PICO9918_V9938_BASE ON CACHE BOOL "" FORCE)
set(PICO9918_V9958_BASE ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../core pico9918_core)

add_executable(player player.c)
target_link_libraries(player PRIVATE pico9918_core)
target_include_directories(player PRIVATE ${CMAKE_BINARY_DIR}/pico9918_core/src)
