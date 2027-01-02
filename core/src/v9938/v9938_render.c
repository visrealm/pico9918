/**
 * \file
 * \brief pico9918-core - V9938 base: display modes
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * The bitmap modes, G4 to G7, onto the 256-byte line every other mode renders to:
 *
 *   mode  pixels      line byte                    LUT class
 *   G4    256 x 4bpp  one pixel, a palette index   DOUBLED
 *   G5    512 x 2bpp  two pixels, a nibble each    PAIRED
 *   G6    512 x 4bpp  two pixels, a nibble each    PAIRED
 *   G7    256 x 8bpp  one pixel, GRB332            DIRECT
 */

#include "impl/pico9918_priv.h"

#if PICO9918_V9938_BASE

#if PICO9918_V9958_BASE && __ARM_FEATURE_SIMD32
#include <arm_acle.h>
#endif

/** \brief the display mode M1-M5 select; the TMS9918A's own modes keep their renderers */
pico9918_mode_t pico9918_v9938_mode(PICO9918_INST_ONLY_ARG)
{
  switch (PICO9918_V9938_MODE_BITS(tms9918))
  {
  case 0x01: return TMS_MODE_TEXT;
  case 0x02: return TMS_MODE_MULTICOLOR;
  case 0x04:
  case 0x08: return TMS_MODE_GRAPHICS_II;
  case 0x09: return TMS_MODE_TEXT80;
  case 0x0C: return TMS_MODE_V9938_G4;
  case 0x10: return TMS_MODE_V9938_G5;
  case 0x14: return TMS_MODE_V9938_G6;
  case 0x1C: return TMS_MODE_V9938_G7;
  default: return TMS_MODE_GRAPHICS_I;
  }
}

/** \brief 212 active lines with R#9 LN, else 192 */
int pico9918_v9938_lines(PICO9918_INST_ONLY_ARG)
{
  return (TMS_REGISTER(tms9918, PICO9918_V9938_REG_MODE3) & PICO9918_V9938_R9_LN) ? 212 : 192;
}

/** \brief bitmap line \p y's 128-byte block: of VRAM, or of each 64KB bank when \p planar */
static inline uint32_t lineBlock(PICO9918_INST_ARG uint32_t y, bool planar)
{
  const uint32_t vy   = (y + TMS_REGISTER(tms9918, PICO9918_V9938_REG_VSCROLL)) & 0xFF;
  const uint32_t mask = ((uint32_t)TMS_REGISTER(tms9918, TMS_REG_NAME_TABLE) << 3) | 7;
  const uint32_t odd =
    (TMS_REGISTER(tms9918, PICO9918_V9938_REG_MODE3) & PICO9918_V9938_R9_EO) ? tms9918->v9938.lineField : 1;

  /* R#2's page stands unless EO shows the other on even fields, or the blink shows it */
  const uint32_t page = (odd & !tms9918->v9938.blinkOn) << 8;
  return mask & ((planar ? 0 : 0x200) | page | vy);
}

/** \brief G4: two 4-bit pixels a byte, colour 0 showing the backdrop \p bg */
static inline void lineG4(const uint8_t* src, uint8_t* pixels, uint32_t n, uint8_t bg)
{
  for (uint32_t i = 0; i < n; ++i)
  {
    const uint8_t b = src[i];
    const uint8_t l = b >> 4, r = b & 0x0F;
    pixels[2 * i]     = l ? l : bg;
    pixels[2 * i + 1] = r ? r : bg;
  }
}

/** \brief G5: four 2-bit pixels a byte, two to each output byte's nibble pair */
static inline void lineG5(const uint8_t* src, uint8_t* pixels, uint32_t n, uint8_t bg)
{
  /* each nibble's two pixels, with colour 0 swapped for the backdrop's */
  uint8_t pair[16];
  for (int k = 0; k < 16; ++k)
  {
    const uint8_t l = k >> 2, r = k & 3;
    pair[k] = (uint8_t)(((l ? l : (bg >> 2) & 3) << 4) | (r ? r : bg & 3));
  }

  for (uint32_t i = 0; i < n; ++i)
  {
    const uint8_t b   = src[i];
    pixels[2 * i]     = pair[b >> 4];
    pixels[2 * i + 1] = pair[b & 0x0F];
  }
}

/** \brief G6: two 4-bit pixels a byte, planar, so even bytes come from the first 64KB and odd from the second */
static inline void lineG6(const uint8_t* even, uint8_t* pixels, uint32_t n, uint8_t bg)
{
  const uint8_t* odd = even + 0x10000;
  const uint8_t bgHi = (uint8_t)(bg << 4);

  for (uint32_t i = 0; i < n; ++i)
  {
    uint8_t b = even[i];
    if (!(b & 0xF0)) b |= bgHi;
    if (!(b & 0x0F)) b |= bg;
    pixels[2 * i] = b;
    b             = odd[i];
    if (!(b & 0xF0)) b |= bgHi;
    if (!(b & 0x0F)) b |= bg;
    pixels[2 * i + 1] = b;
  }
}

/** \brief the 12-bit RGB of a GRB332 byte */
static inline uint16_t rgb12FromGrb332(uint8_t c)
{
  const uint16_t g = PICO9918_RGB333_CH(c >> 5), r = PICO9918_RGB333_CH((c >> 2) & 7);
  const uint16_t b = (uint16_t)((c & 3) * 5);
  return (uint16_t)(r | (((g << 4) | b) << 8));
}

/** \brief G7: a GRB332 pixel a byte, planar like G6, shown through the direct LUT */
static inline void lineG7(const uint8_t* even, uint8_t* pixels, uint32_t n)
{
  const uint8_t* odd = even + 0x10000;

  for (uint32_t i = 0; i < n; ++i)
  {
    pixels[2 * i]     = even[i];
    pixels[2 * i + 1] = odd[i];
  }
}

/** \brief \p n bytes of each bank from \p src, as \p mode's pixels */
static void __time_critical_func(bitmapRun)(pico9918_mode_t mode, const uint8_t* src, uint8_t* pixels, uint32_t n,
                                            uint8_t bg)
{
  switch (mode)
  {
  case TMS_MODE_V9938_G4: lineG4(src, pixels, n, bg); break;
  case TMS_MODE_V9938_G5: lineG5(src, pixels, n, bg); break;
  case TMS_MODE_V9938_G6: lineG6(src, pixels, n, bg); break;
  default: lineG7(src, pixels, n); break;
  }
}

#if PICO9918_V9958_BASE
/** \brief a line byte showing the YJK colour beside it rather than a palette entry */
#define YJK_MARK 0x10

/** \brief the line's YJK colours, with room for R#27 to push the last dots off the end */
static uint32_t yjkLine[TMS9918_PIXELS_X + 8];
static bool yjkPending;

#if __ARM_FEATURE_SIMD32
#define ADD_SAT8 __uqadd8
#define SUB_SAT8 __uqsub8
#else
/** \brief four bytes added to four, each stopping at 255 */
static inline uint32_t addSat8(uint32_t a, uint32_t b)
{
  const uint32_t sum   = ((a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu)) ^ ((a ^ b) & 0x80808080u);
  const uint32_t carry = ((a & b) | ((a | b) & ~sum)) & 0x80808080u;
  return sum | ((carry >> 7) * 0xFF);
}
#define ADD_SAT8(A, B) addSat8(A, B)
#define SUB_SAT8(A, B) (~addSat8(~(A), B))
#endif

/** \brief four dots of a channel, \p c plus \p v in quarter steps clamped to 0-31, as the output's 4 bits.
 *         TRAP: the 0x80 in \p dither's bytes is what stops the sum at 31 */
static inline uint32_t yjkChannel(uint32_t c, int v, uint32_t dither)
{
  const uint32_t each = 0x01010101u;
  const uint32_t sum  = (v < 0) ? SUB_SAT8(c, (uint32_t)-v * each) : ADD_SAT8(c, (uint32_t)v * each);
  return (ADD_SAT8(sum, dither) >> 3) & 0x0F0F0F0Fu;
}

/** \brief G7 as YJK: four dots share J and K; with \p yae an A dot is a palette entry instead */
static void __time_critical_func(lineYJK)(const uint8_t* even, uint8_t* pixels, uint32_t* out, uint32_t n,
                                          bool yae, uint32_t odd0)
{
  const uint8_t* const odd = even + 0x10000;
  const uint32_t yMask     = yae ? 0x78787878u : 0x7C7C7C7Cu;
  const uint32_t aMask     = yae ? 0x01010101u : 0;
  const uint32_t dither    = odd0 ? 0x80848084u : 0x84808480u;
  uint32_t* marks          = (uint32_t*)pixels;

  for (uint32_t i = 0; i < n; i += 2, out += 4)
  {
    const uint32_t d = even[i] | ((uint32_t)odd[i] << 8) | ((uint32_t)even[i + 1] << 16) |
                       ((uint32_t)odd[i + 1] << 24);
    const int k      = (int)(((d & 7) | ((d >> 5) & 0x38)) ^ 32) - 32;
    const int j      = (int)((((d >> 16) & 7) | ((d >> 21) & 0x38)) ^ 32) - 32;
    const uint32_t y = (d >> 1) & yMask;
    const uint32_t a = ((d >> 3) & aMask) * 0xFF;

    *marks++ = (YJK_MARK * 0x01010101u & ~a) | ((d >> 4) & 0x0F0F0F0Fu & a);

    const uint32_t r  = yjkChannel(y, j * 4, dither);
    const uint32_t gb = (yjkChannel(y, k * 4, dither) << 4) | yjkChannel(y + (y >> 2), 2 - 2 * j - k, dither);

    /* 0xGB0R, dots 0 and 2 then 1 and 3 */
    const uint32_t p02 = PICO9918_PIXEL_FROM_RGB12_PAIR((r & 0x00FF00FFu) | ((gb & 0x00FF00FFu) << 8));
    const uint32_t p13 = PICO9918_PIXEL_FROM_RGB12_PAIR(((r >> 8) & 0x00FF00FFu) | (gb & 0xFF00FF00u));
    out[0]             = PICO9918_PIXEL_PAIR(PICO9918_LOW16(p02));
    out[1]             = PICO9918_PIXEL_PAIR(PICO9918_LOW16(p13));
    out[2]             = PICO9918_PIXEL_PAIR(p02 >> 16);
    out[3]             = PICO9918_PIXEL_PAIR(p13 >> 16);
  }
}

/** \brief this line was decoded as YJK, so the expansion and the sprites must treat it so */
bool pico9918_v9958_yjk(PICO9918_INST_ONLY_ARG)
{
  return yjkPending;
}

/** \brief a YJK line to output pixels: a marked byte takes its decoded colour, the rest the palette */
void __time_critical_func(pico9918_v9958_yjk_expand)(uint32_t* dst, const uint8_t* src)
{
  yjkPending = false;
  for (uint32_t i = 0; i < TMS9918_PIXELS_X; i += 4)
  {
    if (*(const uint32_t*)(src + i) == YJK_MARK * 0x01010101u)
      for (uint32_t q = i; q < i + 4; ++q) dst[q] = yjkLine[q];
    else
      for (uint32_t q = i; q < i + 4; ++q)
        dst[q] = (src[q] == YJK_MARK) ? yjkLine[q] : pico9918_palette_lut[src[q]];
  }
}
#endif

/** \brief render bitmap line \p y; with R#8 TP clear colour 0 shows R#7's backdrop */
void __time_critical_func(pico9918_v9938_bitmap_line)(PICO9918_INST_ARG uint32_t y, uint8_t* pixels)
{
  const pico9918_mode_t mode = pico9918_cached_mode;
  const bool transparent     = !(TMS_REGISTER(tms9918, PICO9918_V9938_REG_MODE2) & PICO9918_V9938_R8_TP);
  const uint8_t r7           = TMS_REGISTER(tms9918, TMS_REG_FG_BG_COLOR);
  const uint8_t bg           = transparent ? ((mode == TMS_MODE_V9938_G7) ? r7 : (r7 & 0x0F)) : 0;
  const uint32_t line        = lineBlock(PICO9918_INST y, mode >= TMS_MODE_V9938_G6);
  const uint8_t* const vram  = tms9918->vram.bytes;

  /* colour 0 is the backdrop, so the direct LUT's entry 0 follows it */
  if (mode == TMS_MODE_V9938_G7)
    pico9918_palette_lut[0] = PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(rgb12FromGrb332(bg)));

#if PICO9918_V9958_BASE
  yjkPending = false;
  if (!PICO9918_V9958(tms9918))
#endif
  {
    bitmapRun(mode, vram + (line << 7), pixels, 128, bg);
    return;
  }

#if PICO9918_V9958_BASE
  const uint8_t r25    = TMS_REGISTER(tms9918, PICO9918_V9958_REG_CTRL);
  const uint8_t r26    = TMS_REGISTER(tms9918, PICO9918_V9958_REG_HSCROLL_HI);
  const uint32_t skip  = (r26 & 0x1F) << 2;
  const uint32_t even  = (r25 & PICO9918_V9958_R25_SP2) ? line & ~0x100u : line;
  const uint32_t left  = (r26 & 0x20) ? line : even;
  const uint32_t right = (r26 & 0x20) ? even : line;

  yjkPending = mode == TMS_MODE_V9938_G7 && (r25 & PICO9918_V9958_R25_YJK);
  if (yjkPending)
  {
    const bool yae = r25 & PICO9918_V9958_R25_YAE;
    if (!transparent)
      pico9918_palette_lut[0] = PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(PICO9918_PRAM(tms9918)[0]));
    const uint32_t low  = TMS_REGISTER(tms9918, PICO9918_V9958_REG_HSCROLL_LO);
    const uint32_t edge = pico9918_v9938_border(PICO9918_INST_ONLY);
    for (uint32_t i = 0; i < low; ++i) yjkLine[i] = edge;

    uint32_t* const out  = yjkLine + low;
    const uint32_t split = 2 * (128 - skip);
    lineYJK(vram + (left << 7) + skip, pixels, out, 128 - skip, yae, y & 1);
    if (skip) lineYJK(vram + (right << 7), pixels + split, out + split, skip, yae, y & 1);
  }
  else
  {
    bitmapRun(mode, vram + (left << 7) + skip, pixels, 128 - skip, bg);
    if (skip) bitmapRun(mode, vram + (right << 7), pixels + 2 * (128 - skip), skip, bg);
  }
  pico9918_v9958_shift(PICO9918_INST pixels, TMS9918_PIXELS_X / 4);
#endif
}

/** \brief overdraw TEXT2 line \p y in R#12's colours wherever the blink table selects a character */
void __time_critical_func(pico9918_v9938_text2_blink)(PICO9918_INST_ARG uint32_t y, uint8_t* pixels)
{
  const uint8_t* const r    = &TMS_REGISTER(tms9918, 0);
  const uint8_t* const vram = tms9918->vram.bytes;
  const uint32_t sy         = (uint8_t)(y + r[PICO9918_V9938_REG_VSCROLL]);
  const uint32_t row        = sy >> 3;
  const uint8_t* names      = vram + ((uint32_t)(r[TMS_REG_NAME_TABLE] & 0x7C) << 10) + row * 80;
  const uint8_t* pattern    = vram + ((uint32_t)(r[TMS_REG_PATTERN_TABLE] & 0x3F) << 11) + (sy & 7);

  const uint32_t colors =
    ((r[PICO9918_V9938_REG_COLOR_HI] & PICO9918_V9938_R10_COLOR_HI) << 14) | (r[TMS_REG_COLOR_TABLE] << 6) | 0x3Fu;
  const uint8_t r12     = r[PICO9918_V9938_REG_BLINK_COLOR];
  const uint8_t bg      = r12 & 0x0F;
  const uint8_t fg      = (r12 >> 4) ? (r12 >> 4) : bg;

  pixels += TEXT_PADDING_PX;
  for (uint32_t group = 0; group < 10; ++group)
  {
    /* a bit per character, ten bytes to a row */
    const uint8_t bits = vram[colors & (~0x1FFu | (row * 10 + group))];
    for (uint32_t i = 0; i < 8; ++i)
    {
      if (!(bits & (0x80 >> i))) continue;
      const uint32_t c   = group * 8 + i;
      const uint8_t patt = pattern[names[c] * 8];
      uint8_t* dest      = pixels + c * 3;

      /* six pixels a character, two to an output byte */
      for (uint32_t b = 0; b < 3; ++b)
      {
        const uint8_t hi = (patt & (0x80 >> (2 * b))) ? fg : bg;
        const uint8_t lo = (patt & (0x40 >> (2 * b))) ? fg : bg;
        dest[b]          = (uint8_t)((hi << 4) | lo);
      }
    }
  }
}

/** \brief load the palette LUT with every GRB332 colour, for G7 */
void pico9918_v9938_direct_lut(void)
{
  for (int i = 0; i < 256; ++i)
    pico9918_palette_lut[i] = PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(rgb12FromGrb332((uint8_t)i)));
}

/** \brief R#7's border: GRB332 in G7, a palette entry for each half of the pair in G5, one otherwise */
uint32_t pico9918_v9938_border(PICO9918_INST_ONLY_ARG)
{
  const uint8_t r7 = TMS_REGISTER(tms9918, TMS_REG_FG_BG_COLOR);

  if (pico9918_cached_mode == TMS_MODE_V9938_G7)
    return PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(rgb12FromGrb332(r7)));

  if (pico9918_cached_mode == TMS_MODE_V9938_G5)
    return (uint32_t)PICO9918_PIXEL_FROM_RGB12(PICO9918_PRAM(tms9918)[(r7 >> 2) & 3]) |
           ((uint32_t)PICO9918_PIXEL_FROM_RGB12(PICO9918_PRAM(tms9918)[r7 & 3]) << 16);

  return PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(PICO9918_PRAM(tms9918)[r7 & 0x0F]));
}

#if PICO9918_V9958_BASE
/** \brief R#7's border as four line bytes of the current mode */
static inline uint32_t borderWord(PICO9918_INST_ONLY_ARG)
{
  const uint32_t r7 = TMS_REGISTER(tms9918, TMS_REG_FG_BG_COLOR);
  uint32_t b        = r7 & 0x0F;

  switch (pico9918_cached_mode)
  {
  case TMS_MODE_V9938_G7: b = yjkPending ? YJK_MARK : r7; break;
  case TMS_MODE_V9938_G5: b = ((r7 << 2) & 0x30) | (r7 & 3); break;
  case TMS_MODE_V9938_G6:
  case TMS_MODE_TEXT80: b *= 0x11; break;
  default: break;
  }
  return b * 0x01010101u;
}

/** \brief R#27: move the line's first \p words words right 0-7 dots, a byte each, over the border */
void __time_critical_func(pico9918_v9958_shift)(PICO9918_INST_ARG uint8_t* pixels, uint32_t words)
{
  const uint32_t low = TMS_REGISTER(tms9918, PICO9918_V9958_REG_HSCROLL_LO);
  if (!low) return;

  uint32_t* const line = (uint32_t*)pixels;
  const uint32_t edge  = borderWord(PICO9918_INST_ONLY);
  const uint32_t skip  = low >> 2;
  const uint32_t bits  = (low & 3) * 8;

  for (uint32_t i = words; i-- > skip;)
  {
    const uint32_t prev = (i > skip) ? line[i - skip - 1] : edge;
    line[i]             = bits ? (line[i - skip] << bits) | (prev >> (32 - bits)) : line[i - skip];
  }
  if (skip) line[0] = edge;
}

/** \brief once the sprites are down: R#27 for the text modes, which have none, then MSK */
void __time_critical_func(pico9918_v9958_edge)(PICO9918_INST_ARG uint8_t* pixels)
{
  if (pico9918_cached_mode == TMS_MODE_TEXT || pico9918_cached_mode == TMS_MODE_TEXT80)
    pico9918_v9958_shift(PICO9918_INST pixels, (TEXT_PADDING_PX + TEXT_NUM_COLS * TEXT_CHAR_WIDTH) / 4);

  if (TMS_REGISTER(tms9918, PICO9918_V9958_REG_CTRL) & PICO9918_V9958_R25_MSK)
  {
    uint32_t* const line = (uint32_t*)pixels;
    line[0] = line[1] = borderWord(PICO9918_INST_ONLY);
    if (yjkPending)
    {
      const uint32_t edge = pico9918_v9938_border(PICO9918_INST_ONLY);
      for (uint32_t i = 0; i < 8; ++i) yjkLine[i] = edge;
    }
  }
}
#endif

#endif
