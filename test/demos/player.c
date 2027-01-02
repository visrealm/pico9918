/**
 * \file
 * \brief replay a demo's port traffic through the library and save frames as PPM
 *
 * Project: pico9918
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 *
 *   player <stream> <outdir> [frame ...]     every frame, or only those listed
 *
 * A stream is what a host CPU would do to the VDP, op by op:
 *
 * \verbatim
 *   0x00-0x03 v     write v to port 0-3
 *   0x10 lo hi      wait until active display line lo|hi<<8 is about to be drawn
 *   0x11            wait for the end of the frame
 *   0x12 mask       render a line at a time until the selected status register has a bit of mask set,
 *                   ending frames as it goes: a host polling it
 * \endverbatim
 *
 * Frames render through pico9918_frame_scanline, the path the firmware's VGA layer
 * calls, so a saved frame is the colour the board shows - YJK included, which the
 * indexed line the live harness captures cannot carry.
 */

#include "impl/pico9918_priv.h"

#include "pico9918.h"
#include "pico9918_config.h"
#include "pico9918_frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define H_VIRTUAL_PIXELS 640
#define V_DISPLAY_LINES  480
#define FRAME_RATE_HZ    60.0f
#define CORE_TEMP_C      30.0f
#define FRAMES_AT_START  1000

static PICO9918_FRAME_LINE_BUFFER(pixels, H_VIRTUAL_PIXELS);
static uint8_t image[V_DISPLAY_LINES][H_VIRTUAL_PIXELS][3];

static int vPixelScale      = 1;
static int vVirtualPixels   = V_DISPLAY_LINES;
static uint32_t triggerLine = V_DISPLAY_LINES;
static int y;

static void renderTo(int end)
{
  pico9918_scanline_params_t params = {H_VIRTUAL_PIXELS, (uint16_t)vVirtualPixels, false, 0};
  for (; y < end && y < vVirtualPixels; ++y)
  {
    pico9918_frame_scanline((uint16_t)y, &params, pixels);
    if ((uint32_t)y == triggerLine) pico9918_frame_end_of_scanline();
    for (int r = 0; r < vPixelScale && y * vPixelScale + r < V_DISPLAY_LINES; ++r)
      for (int x = 0; x < H_VIRTUAL_PIXELS; ++x)
      {
        const uint32_t c          = pico9918_pixel_rgb888(pixels[x]);
        image[y * vPixelScale + r][x][0] = (uint8_t)(c >> 16);
        image[y * vPixelScale + r][x][1] = (uint8_t)(c >> 8);
        image[y * vPixelScale + r][x][2] = (uint8_t)c;
      }
  }
}

static void endFrame(void)
{
  renderTo(vVirtualPixels);
  pico9918_frame_porch();
  pico9918_frame_display_t display = {V_DISPLAY_LINES, false, (uint8_t)vPixelScale, (uint16_t)vVirtualPixels};
  const pico9918_frame_geometry_t g = pico9918_frame_end(CORE_TEMP_C, FRAME_RATE_HZ, &display);
  vPixelScale    = display.vPixelScale;
  vVirtualPixels = display.vVirtualPixels;
  triggerLine    = g.triggerScanline;
  y              = 0;
}

static void save(const char* dir, unsigned frame)
{
  char path[512];
  snprintf(path, sizeof(path), "%s/frame%04u.ppm", dir, frame);
  FILE* f = fopen(path, "wb");
  if (!f)
  {
    fprintf(stderr, "cannot write %s\n", path);
    exit(1);
  }
  fprintf(f, "P6\n%d %d\n255\n", H_VIRTUAL_PIXELS, V_DISPLAY_LINES);
  fwrite(image, 1, sizeof(image), f);
  fclose(f);
}

static int wanted(unsigned frame, int argc, char** argv)
{
  if (argc <= 3) return 1;
  for (int i = 3; i < argc; ++i)
    if ((unsigned)atoi(argv[i]) == frame) return 1;
  return 0;
}

int main(int argc, char** argv)
{
  if (argc < 3)
  {
    fprintf(stderr, "usage: player <stream> <outdir> [frame ...]\n");
    return 2;
  }
  FILE* f = fopen(argv[1], "rb");
  if (!f)
  {
    fprintf(stderr, "cannot read %s\n", argv[1]);
    return 1;
  }

  pico9918_init();
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_MDE1_MODE] = PICO9918_MDE1_ACTIVE_HIGH;
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE]  = PICO9918_BASE_V9958;
  pico9918_config_apply_now(PICO9918_INST true);
  if (tms9918->vdpBase != PICO9918_BASE_V9958)
  {
    fprintf(stderr, "this build has no V9958 base\n");
    return 1;
  }
  /* TRAP: a display never enabled switches the diagnostics overlay on after the splash */
  pico9918_write_port(PICO9918_INST 1, 0x40);
  pico9918_write_port(PICO9918_INST 1, 0x81);
  for (int i = 0; i < FRAMES_AT_START; ++i) endFrame();

  unsigned frame = 0;
  int op;
  while ((op = fgetc(f)) != EOF)
  {
    if (op <= 0x03)
    {
      pico9918_write_port(PICO9918_INST (uint8_t)op, (uint8_t)fgetc(f));
      continue;
    }
    if (op == 0x10)
    {
      const int lo = fgetc(f), hi = fgetc(f);
      renderTo((int)pico9918_v_border_impl(PICO9918_INST_ONLY) + (lo | (hi << 8)));
      continue;
    }
    if (op == 0x11)
    {
      endFrame();
      if (wanted(frame, argc, argv)) save(argv[2], frame);
      ++frame;
      continue;
    }
    if (op == 0x12)
    {
      const int mask = fgetc(f);
      while (!(pico9918_read_status(PICO9918_INST_ONLY) & mask))
      {
        if (y >= vVirtualPixels)
        {
          endFrame();
          if (wanted(frame, argc, argv)) save(argv[2], frame);
          ++frame;
        }
        renderTo(y + 1);
      }
      continue;
    }
    fprintf(stderr, "bad op %02x at %ld\n", op, ftell(f) - 1);
    return 1;
  }
  fclose(f);
  printf("%u frames\n", frame);
  return 0;
}
