/**
 * \file
 * \brief pico9918-core - Diagnostics overlay
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 */

#include "diag.h"

#include "overlay/bmp_font.h"

#include "impl/pico9918_priv.h"

#include "gpu/gpu.h"

#include <stdbool.h>
#include <string.h>


typedef struct
{
  union
  {
    uint32_t words[3];
    char digits[sizeof(uint32_t) * 3];
  };
  int start;
} IntString;

static void clear(IntString* number)
{
  number->start    = 0;
  number->words[0] = 0;
  number->words[1] = 0;
  number->words[2] = 0;
}


/* for diagnostics / statistics */
IntString frameTimeStr             = {0};
IntString renderTimePerScanlineStr = {0};
IntString temperatureStr           = {0};
IntString gpuPctStr                = {0};
#if PICO9918_V9938_BASE
IntString cmdPctStr = {0};
static uint32_t cmdProduced, cmdBusy, cmdGpuUs;
#endif
IntString clockMhzStr              = {0};
IntString modeStr                  = {0};
IntString fpsStr                   = {0};
#if PICO9918_DIAG_GPU_FRAME_COUNTER
IntString gpuFrameStr = {0};
#endif
IntString hwVerStr  = {0};
IntString fwVerStr  = {0};
IntString outputStr = {0};

/* host-pushed OUTPUT row units ("@60" / "@50"); the driver encoding is host
   policy, so the label arrives rather than being derived here */
static const char* outputUnitsStr = "";

IntString nameTabStr    = {0};
IntString colorTabStr   = {0};
IntString pattTabStr    = {0};
IntString sprAttTabStr  = {0};
IntString sprPattTabStr = {0};

uint32_t accumulatedRenderTime = 0;
uint32_t accumulatedFrameTime  = 0;
uint32_t accumulatedScanlines  = 0;
uint32_t lastUpdateTime        = 0;

/*
 * Panel colours, expressed through the pixel policy rather than as raw host
 * words. The macro's input is a pram-order value (0xGB0R), so the canonical
 * colour is byte-swapped to feed it: pale cyan 0x07ff -> 0xff07, white 0x0fff ->
 * 0xff0f, grey 0x0888 -> 0x8808.
 *
 * The mask is load-bearing, not tidying: PICO9918_PIXEL_FROM_RGB12 replicates green
 * into bits 15-12, which are dead at the pin boundary but NOT on the RP2040
 * CRT-scanline path, where the whole word is shifted right by one UNMASKED and
 * bit 12 lands in blue's MSB. Without the mask the panel text renders
 * brighter-blue whenever CRT scanlines are enabled. Keep the top nibble clear.
 *
 * 0x0fff is a 12-bit mask on a >= 16-bit type, so this is well-defined at any
 * pixel width, but the *values* only mean BGR12 under the Pico policy - the
 * desktop RGBA8888 policy would need its own literals (no desktop consumer draws
 * these panels today).
 */
#define DIAG_COLOR(pramOrder) ((PICO9918_PIXEL_T)(PICO9918_PIXEL_FROM_RGB12(pramOrder) & 0x0fff))

const PICO9918_PIXEL_T labelColor = DIAG_COLOR(0xff07);
const PICO9918_PIXEL_T valueColor = DIAG_COLOR(0xff0f);
const PICO9918_PIXEL_T unitsColor = DIAG_COLOR(0x8808);

static float precLookup[] = {1.0f, 10.0f, 100.0f, 1000.0f};

/* convert a float to a string */
static void flt2Str(float flt, int prec, IntString* out)
{
  if (prec > 3) prec = 3;
  flt *= precLookup[prec];
  uint32_t number = (uint32_t)(flt + 0.5f);

  out->start              = sizeof(out->digits) - 1;
  out->digits[out->start] = '\0';
  while (prec--)
  {
    out->digits[--out->start] = '0' + (number % 10);
    number /= 10;
  }
  out->digits[--out->start] = '.';
  if (!number)
  {
    out->digits[--out->start] = '0';
  }
  else
  {
    while (number && out->start)
    {
      out->digits[--out->start] = '0' + (number % 10);
      number /= 10;
    }
  }
}

#if PICO9918_DIAG_GPU_FRAME_COUNTER
/* convert an integer to string */
static void uint2Str(uint32_t number, int width, IntString* out)
{
  out->start              = sizeof(out->digits) - 1;
  out->digits[out->start] = '\0';
  while (number && out->start)
  {
    out->digits[--out->start] = '0' + (number % 10);
    number /= 10;
    --width;
  }

  while (width-- > 0)
  {
    out->digits[--out->start] = '0';
  }
}
#endif


/* convert an integer to hex string */
static void uint2hexStr(uint32_t number, int width, IntString* out)
{
  out->start              = sizeof(out->digits) - 1;
  out->digits[out->start] = '\0';
  while (number && out->start)
  {
    uint32_t nibble = number % 16;
    number /= 16;
    if (nibble < 10)
      out->digits[--out->start] = '0' + nibble;
    else
      out->digits[--out->start] = 'A' - 10 + nibble;
    --width;
  }

  while (width-- > 0)
  {
    out->digits[--out->start] = '0';
  }
}

/* glyphs per row of the font image, and the first character it holds */
#define FONT_CHARS 96
#define FONT_FIRST 32

/* TRAP: every glyph's last row is empty in font.png, which is what lets the register panel darken
   that line without drawing it. A font that uses the row needs the shortcut removed. */
#define FONT_BLANK_ROW (PICO9918_DIAG_CHAR_HEIGHT - 1)

/* "R00:", a two pixel gap and two hex digits */
#define REG_PANEL_PIXELS (PICO9918_DIAG_CHAR_WIDTH * 6 + 2)

/* A cell is PICO9918_DIAG_CHAR_WIDTH pixels, so this many ink words wide; the table's
   stride is rounded up to a power of two so indexing it is a shift, not a multiply. */
#define INK_WORDS  (PICO9918_DIAG_CHAR_WIDTH / PICO9918_INK_PIXELS)
#define INK_STRIDE (INK_WORDS <= 4 ? 4 : 8)

/* which pixels of which ink word a glyph's ink lands in, indexed by pattern byte,
   taken from the byte's bits 5..0 left to right */
static PICO9918_INK_T glyphMask[64][INK_STRIDE];

static void PICO9918_IN_FLASH_FUNC(glyphMaskInit)(void)
{
  for (uint32_t b = 0; b < 64; ++b)
  {
    for (uint32_t w = 0; w < INK_WORDS; ++w)
    {
      PICO9918_INK_T m = 0;
      for (uint32_t k = 0; k < PICO9918_INK_PIXELS; ++k)
      {
        if (b & (0x20u >> (w * PICO9918_INK_PIXELS + k))) m |= PICO9918_INK_ONE(k);
      }
      glyphMask[b][w] = m;
    }
  }
}

void PICO9918_IN_FLASH_FUNC(pico9918_diag_init)(void)
{
  glyphMaskInit();

  clear(&frameTimeStr);
  clear(&gpuPctStr);
#if PICO9918_V9938_BASE
  clear(&cmdPctStr);
#endif
#if PICO9918_DIAG_GPU_FRAME_COUNTER
  clear(&gpuFrameStr);
#endif
  clear(&renderTimePerScanlineStr);
  clear(&temperatureStr);
  clear(&clockMhzStr);
  clear(&modeStr);
  clear(&fpsStr);
  clear(&hwVerStr);
  clear(&fwVerStr);

  clear(&nameTabStr);
  clear(&colorTabStr);
  clear(&pattTabStr);
  clear(&sprAttTabStr);
  clear(&sprPattTabStr);
  clear(&outputStr);

}

void pico9918_diag_set_version_info(const char* hwVersion, const char* fwVersion)
{
  if (hwVersion)
  {
    strncpy(hwVerStr.digits, hwVersion, sizeof(hwVerStr.digits) - 1);
    hwVerStr.digits[sizeof(hwVerStr.digits) - 1] = '\0';
    hwVerStr.start                               = 0;
  }

  if (fwVersion)
  {
    strncpy(fwVerStr.digits, fwVersion, sizeof(fwVerStr.digits) - 1);
    fwVerStr.digits[sizeof(fwVerStr.digits) - 1] = '\0';
    fwVerStr.start                               = 0;
  }
}

void pico9918_diag_set_output_name(const char* name, const char* units)
{
  if (name)
  {
    strncpy(outputStr.digits, name, sizeof(outputStr.digits) - 1);
    outputStr.digits[sizeof(outputStr.digits) - 1] = '\0';
    outputStr.start                                = 0;
  }

  if (units) outputUnitsStr = units;
}

const char* modeNames[] = {
  "GFX I", "GFX II", "TEXT", "MULTI", "80 COL",
#ifdef PICO9918_V9938_BASE
  "GFX 4", "GFX 5", "GFX 6", "GFX 7",
#endif
#ifdef PICO9918_SMS_BASE
  "SMS 4",
#endif
};
_Static_assert(sizeof(modeNames) / sizeof(modeNames[0]) == TMS_MODE_COUNT, "a name per mode");

/* set the temperature value to display */
void pico9918_diag_set_temperature(float tempC)
{
  flt2Str(tempC, 2, &temperatureStr);
}

void pico9918_diag_set_clock_hz(float clockHz)
{
  flt2Str(clockHz / 1000000.0f, 1, &clockMhzStr);
}

/* host-pushed timing input. The dropped-frame count needs no push: the frame module
   owns that counter, so the FPS row reads it directly below. */
static float hostFrameRateHz = 0.0f;

void pico9918_diag_set_frame_rate(float frameRateHz)
{
  hostFrameRateHz = frameRateHz;
}

static uint32_t palettePairs[64];

static void updatePalette(PICO9918_INST_ONLY_ARG)
{
  for (int c = 0; c < 64; ++c)
  {
    /* WARNING: the trailing `& 0xfff` is load-bearing, so do not swap this for pico9918_palette_lut.
       The LUT replicates green into bits 15-12, and the RP2040 CRT-dim path shifts the pixel pair
       right UNMASKED, landing bit 12 in blue's MSB. */
    uint32_t color = PICO9918_PRAM(tms9918)[c] & 0xFF0F;
    color |= (color & 0xf000) >> 8;
    color &= 0xfff;
    palettePairs[c] = color | (color << 16);
  }
}

/* update diagnostics values */
void pico9918_diag_update(PICO9918_INST_ARG uint32_t frameCount)
{
  const uint32_t framesPerUpdate = 1 << 2;

  if (tms9918->config[PICO9918_CONF_DIAG_PALETTE]) updatePalette(PICO9918_INST_ONLY);

  /* read off the count, so a panel's phase cannot depend on which others are enabled */
  const uint32_t phase = frameCount & (framesPerUpdate - 1);
  if (tms9918->config[PICO9918_CONF_DIAG_PERFORMANCE])
  {
    if (phase == 0)
    {
      flt2Str((float)(accumulatedFrameTime / framesPerUpdate) / 1000.0f, 3, &frameTimeStr);

      /* samples are whole microseconds, but their average resolves far finer */
      if (accumulatedScanlines)
      {
        flt2Str((float)accumulatedRenderTime / accumulatedScanlines, 2, &renderTimePerScanlineStr);
      }

      accumulatedRenderTime = accumulatedFrameTime = accumulatedScanlines = 0;

      uint32_t currentTime = PICO9918_HOST_TIME_US();

      /* currentTime MUST be the later reading: reversed, this underflows and the row reads 0% or 100% */
      uint32_t totalTime = currentTime - lastUpdateTime;

      float gpuPct = (pico9918_gpu_time(totalTime) / (float)totalTime) * 100.0f;
#if PICO9918_V9938_BASE
      const uint32_t busy = tms9918->v9938.cmd.busy, produced = tms9918->v9938.cmd.produced;
#if PICO9918_GPU_BUDGETED
      const uint32_t gpuUs = (uint32_t)(tms9918->gpuCmdCharged / 16000);
#else
      const uint32_t gpuUs = tms9918->v9938.gpuCmdUs;
#endif
      float cmdPct         = (gpuUs - cmdGpuUs) * 100.0f / (float)totalTime;
      if (produced != cmdProduced) cmdPct += (busy - cmdBusy) * 100.0f / (float)(produced - cmdProduced);
      flt2Str(cmdPct, 4, &cmdPctStr);
      cmdProduced = produced;
      cmdBusy     = busy;
      cmdGpuUs    = gpuUs;
#endif
      flt2Str(gpuPct, 4, &gpuPctStr);
      pico9918_gpu_reset_time();

#if PICO9918_DIAG_GPU_FRAME_COUNTER
      uint2Str(pico9918_gpu_frame_count, 1, &gpuFrameStr);
#endif

      lastUpdateTime = currentTime;
    }

    if (phase == 3)
    {
      flt2Str((16.0f - pico9918_dropped_frames_count) * (hostFrameRateHz / 16.0f), 2, &fpsStr);
    }
  }

  if (tms9918->config[PICO9918_CONF_DIAG_ADDRESS])
  {
    if (phase == 2)
    {
      uint2hexStr((TMS_REGISTER(tms9918, TMS_REG_NAME_TABLE) & 0x0f) << 10, 4, &nameTabStr);

      uint8_t mask = (pico9918_display_mode(PICO9918_INST_ONLY) == TMS_MODE_GRAPHICS_II) ? 0x80 : 0xff;
      uint2hexStr((TMS_REGISTER(tms9918, TMS_REG_COLOR_TABLE) & mask) << 6, 4, &colorTabStr);

      mask = (pico9918_display_mode(PICO9918_INST_ONLY) == TMS_MODE_GRAPHICS_II) ? 0x04 : 0x07;
      uint2hexStr(((TMS_REGISTER(tms9918, TMS_REG_PATTERN_TABLE) & mask) << 11) & 0xffff, 4, &pattTabStr);

      uint2hexStr((TMS_REGISTER(tms9918, TMS_REG_SPRITE_ATTR_TABLE) & 0x7f) << 7, 4, &sprAttTabStr);
      uint2hexStr((TMS_REGISTER(tms9918, TMS_REG_SPRITE_PATT_TABLE) & 0x07) << 11, 4, &sprPattTabStr);

      const char* s = modeNames[pico9918_display_mode(PICO9918_INST_ONLY)];
      char* d       = modeStr.digits;
      while (*s)
      {
        *d++ = *s++;
      }
      *d = 0;
    }
  }
}

/* ink words [activeLo, activeHi) hold the picture; the rest of the line is border, darkened once into borderInk */
static PICO9918_INK_T borderInk;
static uint32_t activeLo, activeHi;

PICO9918_INLINE bool overBorder(uint32_t word, uint32_t words)
{
  return word >= activeHi || word + words <= activeLo;
}

PICO9918_INLINE void borderGlyph(PICO9918_INK_T* p, PICO9918_INK_T ink, const PICO9918_INK_T* __restrict m)
{
  for (int w = 0; w < INK_WORDS; ++w) p[w] = (ink & m[w]) | (borderInk & ~m[w]);
}

static int renderText(uint16_t scanline, const char* text, uint16_t x, uint16_t y, PICO9918_PIXEL_T fg,
                      PICO9918_PIXEL_T* pixels)
{
  const int fontY = scanline - y;
  if (fontY < 0 || fontY >= PICO9918_DIAG_CHAR_HEIGHT) return x;

  /* biased by the first character the image holds, so the loop indexes it directly */
  const uint8_t* __restrict fontRow = font + fontY * FONT_CHARS - FONT_FIRST;
  const uint8_t* __restrict s       = (const uint8_t*)text;
  const PICO9918_INK_T ink            = PICO9918_INK_FILL(fg);
  PICO9918_INK_T* const base          = (PICO9918_INK_T*)pixels;
  uint32_t i                          = x / PICO9918_INK_PIXELS;
  uint32_t c                          = *s++;

  /* the background comes from the one mask: half the table and one load fewer */
  for (; c && i + INK_WORDS <= activeLo; c = *s++, i += INK_WORDS) borderGlyph(base + i, ink, glyphMask[fontRow[c]]);
  for (; c && i < activeHi; c = *s++, i += INK_WORDS)
  {
    const PICO9918_INK_T* __restrict m = glyphMask[fontRow[c]];
    for (int w = 0; w < INK_WORDS; ++w) base[i + w] = (ink & m[w]) | (PICO9918_INK_DARKEN(base[i + w]) & ~m[w]);
  }
  for (; c; c = *s++, i += INK_WORDS) borderGlyph(base + i, ink, glyphMask[fontRow[c]]);
  return i * PICO9918_INK_PIXELS;
}

int pico9918_diag_render_text(uint16_t scanline, const char* text, uint16_t x, uint16_t y, PICO9918_PIXEL_T fg,
                           PICO9918_PIXEL_T* pixels)
{
  activeLo = 0;
  activeHi = UINT32_MAX;
  return renderText(scanline, text, x, y, fg, pixels);
}


/* one row of a panel string, whose origin is the top of the screen */
PICO9918_INLINE int renderRow(uint16_t row, const char* text, uint16_t x, PICO9918_PIXEL_T fg,
                            PICO9918_PIXEL_T* pixels)
{
  return renderText(row, text, x, 0, fg, pixels);
}


/* render a bcd value scanline
 *
 * PICO9918_INLINE, not a bare `inline`: there is no external definition of this
 * anywhere, so a plain C99 inline makes a desktop -O0 build emit calls to a symbol
 * that does not exist. TU-local - nothing outside this file names it. */
PICO9918_INLINE int renderNum(uint16_t row, IntString* str, uint16_t x, PICO9918_PIXEL_T fg, PICO9918_PIXEL_T* pixels)
{
  return renderRow(row, str->digits + str->start, x, fg, pixels);
}


void pico9918_diag_update_render_time(uint32_t renderTime, uint32_t frameTime)
{
  ++accumulatedScanlines;
  accumulatedRenderTime += renderTime;
  accumulatedFrameTime += frameTime;
}


/* darken a run with no glyph over it, whose origin and count are both whole ink words */
static int backgroundPixels(int xPos, int count, PICO9918_PIXEL_T* pixels)
{
  PICO9918_INK_T* p = (PICO9918_INK_T*)(pixels + xPos);
  const int words   = count / PICO9918_INK_PIXELS;
  if (words <= 0) return xPos + count;

  if (overBorder(xPos / PICO9918_INK_PIXELS, words))
  {
    for (int i = words; i > 0; --i) *p++ = borderInk;
  }
  else
  {
    for (int i = words; i > 0; --i)
    {
      *p = PICO9918_INK_DARKEN(*p);
      ++p;
    }
  }
  return xPos + count;
}


/* one font row of a string over a plain background, so no pixel is read back */
static PICO9918_INK_T* opaqueRow(int fontY, const char* text, PICO9918_PIXEL_T fg, PICO9918_INK_T bg,
                                 PICO9918_INK_T* p)
{
  const uint8_t* __restrict fontRow = font + fontY * FONT_CHARS - FONT_FIRST;
  const PICO9918_INK_T flip           = PICO9918_INK_FILL(fg) ^ bg;
  uint32_t c;
  while ((c = (uint8_t)*text++) != 0)
  {
    const PICO9918_INK_T* __restrict m = glyphMask[fontRow[c]];
    for (int w = 0; w < INK_WORDS; ++w) p[w] = bg ^ (flip & m[w]);
    p += INK_WORDS;
  }
  return p;
}


// register numbers to render
static const uint8_t extReg[] = {10, 11, 15, 19, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                                 35, 36, 37, 38, 48, 49, 50, 51, 54, 55, 56, 57, 58, 59, 63};

const uint32_t leftXPos = 2;

static void renderLeft(const char* label, IntString* val, const char* units, uint16_t row,
                       PICO9918_PIXEL_T* pixels)
{
  uint32_t xPos = leftXPos;
  xPos          = renderRow(row, label, xPos, labelColor, pixels);
  xPos          = renderNum(row, val, xPos, valueColor, pixels);
  xPos          = renderRow(row, units, xPos, unitsColor, pixels);
  xPos          = backgroundPixels(xPos, 96 - xPos, pixels);
}

static void diagHwVer(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("HWVER :", &hwVerStr, "", row, pixels);
}

static void diagFwVer(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("FWVER :", &fwVerStr, "", row, pixels);
}

static void diagRenderTime(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("FRAME :", &frameTimeStr, "&S", row, pixels);
}

static void diagScanlineRenderTime(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("RENDER:", &renderTimePerScanlineStr, "US", row, pixels);
}

static void diagGpuTime(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("GPU   :", &gpuPctStr, "%", row, pixels);
}

#if PICO9918_V9938_BASE
static void diagCmdTime(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("CMD   :", &cmdPctStr, "%", row, pixels);
}
#endif

#if PICO9918_DIAG_GPU_FRAME_COUNTER
static void diagGpuFrames(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("GPU FR:", &gpuFrameStr, "", row, pixels);
}
#endif

static void diagFPS(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("FPS   :", &fpsStr, "FPS", row, pixels);
}

static void diagTemp(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("TEMP  :", &temperatureStr, "^C", row, pixels);
}

static void diagOutput(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("OUTPUT:", &outputStr, outputUnitsStr, row, pixels);
}

static void diagClock(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("CLOCK :", &clockMhzStr, "MHZ", row, pixels);
}

static void diagNameTab(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("NAME  :>", &nameTabStr, "", row, pixels);
}

static void diagColorTab(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("COLOR :>", &colorTabStr, "", row, pixels);
}

static void diagPattTab(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("PATT  :>", &pattTabStr, "", row, pixels);
}

static void diagSprAttrTab(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("SP ATR:>", &sprAttTabStr, "", row, pixels);
}

static void diagSprPattTab(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("SP PAT:>", &sprPattTabStr, "", row, pixels);
}

static void diagMode(uint16_t row, PICO9918_PIXEL_T* pixels)
{
  renderLeft("MODE  :", &modeStr, "", row, pixels);
}

typedef void (*DiagPtr)(uint16_t, PICO9918_PIXEL_T*);

static DiagPtr const configDiags[] = {&diagHwVer, &diagFwVer, &diagClock, &diagOutput};

static DiagPtr const performanceDiags[] = {&diagRenderTime,
                                           &diagScanlineRenderTime,
                                           &diagFPS,
                                           &diagGpuTime,
#if PICO9918_V9938_BASE
                                           &diagCmdTime,
#endif
#if PICO9918_DIAG_GPU_FRAME_COUNTER
                                           &diagGpuFrames,
#endif
                                           &diagTemp};

static DiagPtr const addressDiags[] = {&diagMode,    &diagNameTab,    &diagColorTab,
                                       &diagPattTab, &diagSprAttrTab, &diagSprPattTab};

/* every row any group can claim, plus the blank one each leaves after it */
static DiagPtr leftDiags[sizeof(configDiags) / sizeof(configDiags[0]) +
                         sizeof(performanceDiags) / sizeof(performanceDiags[0]) +
                         sizeof(addressDiags) / sizeof(addressDiags[0]) + 3] = {0};
static int leftDiagRows                                                      = 0;

void pico9918_diag_config_updated(PICO9918_INST_ONLY_ARG)
{
  memset(leftDiags, 0, sizeof(leftDiags));

  leftDiagRows = 0;

  if (tms9918->config[PICO9918_CONF_DIAG_CONFIG])
  {
    for (int j = 0; j < sizeof(configDiags) / sizeof(void*); ++j) leftDiags[leftDiagRows++] = configDiags[j];
    leftDiagRows++;
  }

  if (tms9918->config[PICO9918_CONF_DIAG_PERFORMANCE])
  {
    for (int j = 0; j < sizeof(performanceDiags) / sizeof(void*); ++j) leftDiags[leftDiagRows++] = performanceDiags[j];
    leftDiagRows++;
  }

  if (tms9918->config[PICO9918_CONF_DIAG_ADDRESS])
  {
    for (int j = 0; j < sizeof(addressDiags) / sizeof(void*); ++j) leftDiags[leftDiagRows++] = addressDiags[j];
    leftDiagRows++;
  }
}

/* two swatches of eight pixels, each followed by a black one, in nine words */
static void renderPalette(int row, PICO9918_PIXEL_T* pixels)
{
  uint32_t* p = (uint32_t*)(pixels + leftXPos);
  if (row == 5)
  {
    for (int i = 0; i < 32 * 9; ++i) *p++ = 0;
    return;
  }
  for (int c = 0; c < 64; c += 2, p += 9)
  {
    const uint32_t a = palettePairs[c], b = palettePairs[c + 1];
    p[0] = a;
    p[1] = a;
    p[2] = a;
    p[3] = a;
    p[4] = b & 0xFFFF0000u;
    p[5] = b;
    p[6] = b;
    p[7] = b;
    p[8] = b & 0xFFFFu;
  }
}


void pico9918_diag_render(PICO9918_INST_ARG uint16_t y, uint32_t vVirtualPixels, PICO9918_PIXEL_T* pixels)
{
  pico9918_diag_render_span(PICO9918_INST y, vVirtualPixels, pixels, 0, 0);
}

void pico9918_diag_render_span(PICO9918_INST_ARG uint16_t y, uint32_t vVirtualPixels, PICO9918_PIXEL_T* pixels,
                               uint32_t lo, uint32_t hi)
{
  /* line 0 has no row above it, and the subtraction below would wrap it to 65535 */
  if (y == 0) return;
  y -= 1; // vertical border

  activeLo  = lo;
  activeHi  = hi;
  borderInk = PICO9918_INK_DARKEN(*(const PICO9918_INK_T*)pixels);

  // palette
  const int paletteRow = (int)y + 20 - (int)vVirtualPixels;
  if (tms9918->config[PICO9918_CONF_DIAG_PALETTE] && paletteRow >= 0 && paletteRow < 6)
    renderPalette(paletteRow, pixels);

  /* TRAP: not `/ 6u` and `/ 10u` - each is a call into the divider wrapper, on every line.
     Exact for a 16-bit y, and below for a row under 1029. */
  const unsigned diagRow6 = ((unsigned)y * 0xAAABu) >> 18;
  int diagRow             = (int)diagRow6;
  int row                 = (int)((unsigned)y - diagRow6 * 6u);

  int maxReg = 8;
  if (PICO9918_UNLOCKED(tms9918))
  {
    maxReg += sizeof(extReg) / sizeof(extReg[0]);
  }

  // left panels
  if (diagRow < leftDiagRows && leftDiags[diagRow] != NULL)
  {
    leftDiags[diagRow](row, pixels);
  }

  // registers
  if (tms9918->config[PICO9918_CONF_DIAG_REGISTERS] && (diagRow < maxReg))
  {
    if (diagRow >= 8)
    {
      diagRow = extReg[diagRow - 8];
    }

    /* TRAP: the panel lies wholly in the right border, at every board width and V9938 adjust, so
       one darkened border word stands in for reading each pixel back. Widen it and that breaks. */
    PICO9918_INK_T*      p  = (PICO9918_INK_T*)(pixels + 634 - REG_PANEL_PIXELS);
    const PICO9918_INK_T bg = PICO9918_INK_DARKEN(*p);
    if (row == FONT_BLANK_ROW)
    {
      for (int i = 0; i < REG_PANEL_PIXELS / PICO9918_INK_PIXELS; ++i) p[i] = bg;
      return;
    }

    static const char hexDigit[] = "0123456789ABCDEF";
    const unsigned    value      = TMS_REGISTER(tms9918, diagRow);
    const unsigned    regTens    = ((unsigned)diagRow * 205u) >> 11;
    const char label[] = {'R', '0' + regTens, '0' + ((unsigned)diagRow - regTens * 10u), ':', 0};
    const char hex[]   = {hexDigit[value >> 4], hexDigit[value & 0xf], 0};
    p = opaqueRow(row, label, labelColor, bg, p);
    for (int i = 0; i < 2 / PICO9918_INK_PIXELS; ++i) *p++ = bg;
    opaqueRow(row, hex, valueColor, bg, p);
  }
}
