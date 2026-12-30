/**
 * \file
 * \brief pico9918-core - Palette to pixel-pair LUT
 *
 * Copyright (c) 2021 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Builds the 256-entry LUT that the scanline expansion consumes. The indexed
 * scanline buffer is always a 256-byte stream; only the meaning of a byte
 * changes per mode, so the build is selected once per rebuild and never per
 * pixel.
 *
 * The colour transform itself is host policy - PICO9918_PIXEL_FROM_RGB12 - so
 * this TU is portable and the Pico build still emits the BGR12 pair trick.
 * (A pram entry is byte-swapped RGB444, 0xGB0R; the macro's input contract is
 * documented in platform/pico/platform_pico.h.)
 */

#include "impl/pico9918_priv.h"

/*
 * The pixel LUT. Regular SRAM, NOT a scratch bank - preserved from the
 * firmware exactly; scratch-placing it is a separate measured experiment.
 */
PICO9918_PALETTE_LUT_T __aligned(4) pico9918_palette_lut[256];

#if !PICO9918_SINGLE_INSTANCE
const pico9918_t* pico9918_palette_owner = 0;
#endif

/* TRAP: here, not beside the instance in pico9918.c. There the compiler sees through them and
   every access goes back to costing its own literal. */
#if PICO9918_SINGLE_INSTANCE && PICO9918_BASE_POINTERS
extern pico9918_t __aligned(256) tms9918Inst;
uint8_t* const pico9918_regs_base = PICO9918_REGISTERS(&tms9918Inst);
uint8_t* const pico9918_bus_base  = (uint8_t*)&tms9918Inst + offsetof(pico9918_t, currentAddress);
#endif

/* Word reads over the uint16_t palette, so the two-entry load is not a strict-aliasing
   violation. Both entries are converted from that one load - see
   PICO9918_PIXEL_FROM_RGB12_PAIR, which is the same policy applied to each half. */
typedef uint32_t PICO9918_MAY_ALIAS pico9918_aliasing_u32_t;
_Static_assert(_Alignof(pico9918_t) >= 4, "palette LUT build requires word alignment");
_Static_assert(offsetof(pico9918_t, PICO9918_PRAM_FIELD) % 4 == 0, "palette LUT build must be word aligned");

/*
 * Raw PRAM as of the last rebuild, and the layout it was built for: 0 means there is no
 * shadow yet, otherwise pixelsDoubled + 1, so .bss zero-init reads as "rebuild".
 *
 * The GPU-busy status bit is a suspicion, not an announcement - a running GPU program
 * could have written the palette - so it asks for a rebuild on every active line of every
 * frame the GPU runs on. Comparing the 32 words the rebuild would read costs a fraction of
 * converting them, and the answer is almost always that nothing changed.
 */
static uint32_t paletteShadow[32];
static uint8_t paletteShadowLayout;

/* Convert two adjacent palette entries as doubled pixels. */
static inline void cachePixelPair(PICO9918_PALETTE_LUT_T* dest, const uint16_t* source)
{
  const pico9918_aliasing_u32_t* alignedSource =
    (const pico9918_aliasing_u32_t*)PICO9918_ASSUME_ALIGNED(source, 4);
  const uint32_t packed                 = PICO9918_PIXEL_FROM_RGB12_PAIR(*alignedSource);
  dest[0]                               = PICO9918_PIXEL_PAIR(PICO9918_LOW16(packed));
  dest[1]                               = PICO9918_PIXEL_PAIR(packed >> 16);
}

PICO9918_NOINLINE void pico9918_palette_regenerate(PICO9918_INST_ONLY_ARG)
{
#if PICO9918_V9938_BASE
  const pico9918_mode_t mode = pico9918_display_mode(PICO9918_INST_ONLY);
  const bool pixelsDoubled   = mode != TMS_MODE_V9938_G5 && mode != TMS_MODE_V9938_G6 &&
                             (mode != TMS_MODE_TEXT80 || pico9918_line_bytes(PICO9918_INST_ONLY) != TMS9918_PIXELS_X);
  const uint8_t layout = (mode == TMS_MODE_V9938_G7) ? 3 : (uint8_t)(pixelsDoubled + 1);
#else
  const bool pixelsDoubled = pico9918_display_mode(PICO9918_INST_ONLY) != TMS_MODE_TEXT80 ||
                             pico9918_line_bytes(PICO9918_INST_ONLY) != TMS9918_PIXELS_X;
#define layout ((uint8_t)(pixelsDoubled + 1))
#endif
  const uint16_t* source   = PICO9918_PRAM(tms9918);
  const pico9918_aliasing_u32_t* words =
    (const pico9918_aliasing_u32_t*)PICO9918_ASSUME_ALIGNED(source, 4);

  /* LOAD-BEARING: only the GPU-busy term is overridden here. Every explicit palDirty
   * setter still forces the rebuild, so a caller that dirties the LUT for a reason the
   * source words cannot show - a conversion policy change, a reset to the same colours -
   * keeps the behaviour it had. */
  if (!tms9918->palDirty && paletteShadowLayout == layout
#if !PICO9918_SINGLE_INSTANCE
      && pico9918_palette_owner == tms9918
#endif
  )
  {
    uint32_t diff = 0;
    for (int i = 0; i < 32; ++i) diff |= words[i] ^ paletteShadow[i];
    if (diff == 0) return;
  }

  /* LOAD-BEARING: the clear precedes every read of PRAM below, shadow included. A GPU
   * palette write landing after it faults the guard and sets the flag again, so the line
   * after this one rebuilds; clearing last would swallow that write for good. */
  tms9918->palDirty = 0;
#if !PICO9918_SINGLE_INSTANCE
  pico9918_palette_owner = tms9918;
#endif

  for (int i = 0; i < 32; ++i) paletteShadow[i] = words[i];
  paletteShadowLayout = layout;

#if PICO9918_V9938_BASE
  if (layout == 3)
  {
    pico9918_v9938_direct_lut();
    return;
  }
#endif
  if (pixelsDoubled)
  {
    for (int i = 0; i < 64; i += 8)
    {
      cachePixelPair(pico9918_palette_lut + i + 0, source + i + 0);
      cachePixelPair(pico9918_palette_lut + i + 2, source + i + 2);
      cachePixelPair(pico9918_palette_lut + i + 4, source + i + 4);
      cachePixelPair(pico9918_palette_lut + i + 6, source + i + 6);
    }
  }
  else
  {
    uint16_t __aligned(4) tmpPal[16];
    for (int i = 0; i < 16; i += 2)
    {
      pico9918_aliasing_u32_t* dest    = (pico9918_aliasing_u32_t*)PICO9918_ASSUME_ALIGNED(tmpPal + i, 4);
      *dest                     = PICO9918_PIXEL_FROM_RGB12_PAIR(words[i >> 1]);
    }
    for (int high = 0; high < 16; ++high)
    {
      const uint32_t highPixel      = tmpPal[high];
      PICO9918_PALETTE_LUT_T* dest    = pico9918_palette_lut + (high << 4);
      PICO9918_NO_UNROLL
      for (int low = 0; low < 16; low += 2)
      {
        const pico9918_aliasing_u32_t* pairSource =
          (const pico9918_aliasing_u32_t*)PICO9918_ASSUME_ALIGNED(tmpPal + low, 4);
        uint32_t pair                      = *pairSource;
        dest[low]                          = (pair << 16) | highPixel;
        dest[low + 1]                      = (pair & 0xFFFF0000) | highPixel;
      }
    }
  }
}
#undef layout
