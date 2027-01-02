/**
 * \file
 * \brief pico9918-core - SMS base: the 315-5246's ports, registers and Mode 4
 *
 * Copyright (c) 2027 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Behaviour follows Charles MacDonald's Sega Master System VDP documentation, and Genesis
 * Plus GX where it is silent. The TMS9918A modes keep their own renderers and palette; colour
 * RAM is the top half of PRAM:
 *
 *   PRAM    use
 *   0-15    the TMS9918A palette
 *   32-47   colour RAM 0-15, the background's first palette
 *   48-63   colour RAM 16-31, the background's second palette, the sprites and the backdrop
 */

#include "impl/pico9918_priv.h"
#include "pico9918_frame.h"

#if PICO9918_SMS_BASE

#include <string.h>

#define SMS_LAST_REG   10
#define SMS_CRAM       32
#define SMS_BACKDROP   3 /* R#24's tile palette: the backdrop is colour RAM 16-31 */
#define SMS_LAST_SPR   0xD0
#define SMS_SPRITES    64
#define SMS_LINE_SPR   8
#define SMS_NAME_ROWS  28

#define SMS_NIBBLES 0x0F0F0F0F

/**
 * \brief a pattern row's four planes as eight pixels, by exchanging bits across their diagonal
 *
 *   byte          0    1    2    3
 *   high nibble   px3  px2  px1  px0
 *   low nibble    px7  px6  px5  px4
 */
static inline uint32_t planarToPixels(uint32_t planes)
{
  uint32_t swap = (planes ^ (planes >> 14)) & 0x0000CCCC;
  planes ^= swap ^ (swap << 14);
  swap = (planes ^ (planes >> 7)) & 0x00AA00AA;
  return planes ^ swap ^ (swap << 7);
}

/** \brief the same pixels with the leftmost in byte 0 */
static inline uint32_t leftmostFirst(uint32_t pixels)
{
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_bswap32(pixels);
#else
  return (pixels >> 24) | ((pixels >> 8) & 0xFF00) | ((pixels << 8) & 0xFF0000) | (pixels << 24);
#endif
}

/** \brief a control port write: the top two bits of the second byte pick what it does */
void __time_critical_func(pico9918_sms_write_ctrl)(PICO9918_INST_ARG uint8_t data)
{
  if (tms9918->regWriteStage == 0)
  {
    tms9918->regWriteStage0Value = data;
    tms9918->regWriteStage       = 1;

    /* the address takes the low byte at once */
    tms9918->currentAddress = (tms9918->currentAddress & 0x3F00) | data;
    return;
  }
  tms9918->regWriteStage  = 0;
  tms9918->currentAddress = ((uint32_t)(data & 0x3F) << 8) | tms9918->regWriteStage0Value;

  /* R#47's data port bit sends data writes to colour RAM */
  TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_CONTROL) = (data >= 0xC0) ? PICO9918_R47_DATA_PORT : 0;

  if (data < 0x40)
  {
    tms9918->readAheadBuffer = tms9918->vram.bytes[tms9918->currentAddress & VRAM_MASK];
    ++tms9918->currentAddress;
    return;
  }
  if ((data & 0xC0) != 0x80) return;

  const uint8_t value = tms9918->regWriteStage0Value;
  const uint8_t reg   = data & 0x0F;

  /* the F18A unlock's own register number, which no Master System program writes */
  if (data == (0x80 | PICO9918_REG_UNLOCK))
    pico9918_write_reg_value_impl(PICO9918_INST data, value);
  else if (reg <= TMS_REG_7)
  {
    pico9918_write_reg_value_impl(PICO9918_INST 0x80 | reg, value);
    if (reg == TMS_REG_0)
      TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_SELECT) = (value & PICO9918_SMS_R0_M4) ? SMS_BACKDROP : 0;
  }
  else if (reg <= SMS_LAST_REG)
  {
    TMS_REGISTER(tms9918, reg) = value;
    tms9918->unlockCount       = 0;
  }
}

/** \brief a data port write to colour RAM, --BBGGRR */
void __time_critical_func(pico9918_sms_write_cram)(PICO9918_INST_ARG uint8_t data)
{
  const uint32_t r = (data & 3) * 5, g = ((data >> 2) & 3) * 5, b = ((data >> 4) & 3) * 5;

  tms9918->regWriteStage   = 0;
  tms9918->readAheadBuffer = data;

  PICO9918_PRAM(tms9918)[SMS_CRAM + (tms9918->currentAddress & 0x1F)] = (uint16_t)(r | (((g << 4) | b) << 8));
  ++tms9918->currentAddress;
  tms9918->palDirty = 1;
}

/** \brief power-on state: Mode 4's registers, black colour RAM */
void pico9918_sms_reset(PICO9918_INST_ONLY_ARG)
{
  memset(&tms9918->sms, 0, sizeof(tms9918->sms));
  memset(&TMS_REGISTER(tms9918, 0), 0, SMS_LAST_REG + 1);
  TMS_REGISTER(tms9918, PICO9918_SMS_REG_LINE)          = 0xFF;
  TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_SELECT)    = 0;
  TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_CONTROL)   = 0;
  TMS_REGISTER(tms9918, PICO9918_REG_VRAM_INC)          = 1;
  memset(&PICO9918_PRAM(tms9918)[SMS_CRAM], 0, 32 * sizeof(uint16_t));
  tms9918->currentAddress = 0;
  tms9918->palDirty       = 1;
}

/** \brief 192 active lines, or 224 or 240 in Mode 4 with M2 and one of M1 and M3 */
int pico9918_sms_lines(PICO9918_INST_ONLY_ARG)
{
  if ((TMS_REGISTER(tms9918, TMS_REG_0) & (PICO9918_SMS_R0_M4 | PICO9918_SMS_R0_M2)) ==
      (PICO9918_SMS_R0_M4 | PICO9918_SMS_R0_M2))
  {
    const uint8_t m13 = TMS_REGISTER(tms9918, TMS_REG_1) & (TMS_R1_MODE_TEXT | TMS_R1_MODE_MULTICOLOR);
    if (m13 == TMS_R1_MODE_TEXT) return 224;
    if (m13 == TMS_R1_MODE_MULTICOLOR) return 240;
  }
  return 192;
}

/** \brief as display line \p line starts: latch the scrolls and count down to the line interrupt */
void __time_critical_func(pico9918_sms_line_start)(PICO9918_INST_ARG uint32_t line)
{
  pico9918_sms_t* const s = &tms9918->sms;

  /* latched ahead of the interrupt, so what its handler writes is for the line after */
  s->hscroll = TMS_REGISTER(tms9918, PICO9918_SMS_REG_HSCROLL);

  if (line == 0)
  {
    s->lineCounter = TMS_REGISTER(tms9918, PICO9918_SMS_REG_LINE);
    s->vscroll     = TMS_REGISTER(tms9918, PICO9918_SMS_REG_VSCROLL);
  }

  /* the line below the picture counts too */
  if (line > (uint32_t)pico9918_v_pixels_impl(PICO9918_INST_ONLY) || s->lineCounter--) return;

  s->lineCounter = TMS_REGISTER(tms9918, PICO9918_SMS_REG_LINE);
  TMS_STATUS(tms9918, PICO9918_SR_IDENT) |= PICO9918_SR1_HF;
  pico9918_frame_update_interrupts(PICO9918_INST pico9918_frame_status_impl(PICO9918_INST_ONLY) &
                                   PICO9918_SR0_SPRITE_NUM);
}

/* A line of bits, leftmost in the top bit of word 0. Pixel x is bit x + SMS_BIT_X, so a sprite can
   start off the left edge */
#define SMS_BIT_X     16
#define SMS_BIT_WORDS ((SMS_BIT_X + TMS9918_PIXELS_X + 32 + 31) / 32)

/** \brief a bit for each of four pixels that is not colour 0, leftmost in bit 3 */
static inline uint32_t solidBits(uint32_t quad)
{
  return ((((quad + SMS_NIBBLES) >> 4) & 0x01010101) * 0x08040201) >> 24;
}

/**
 * \brief draw line \p y's background to \p pixels, from a word boundary. Sets a bit in \p over for
 *        each pixel that goes over the sprites
 */
static inline void background(PICO9918_INST_ARG uint32_t y, uint32_t scroll, bool tall, uint8_t* over, uint32_t* out)
{
  const uint8_t r2     = TMS_REGISTER(tms9918, TMS_REG_NAME_TABLE);
  const uint8_t* vram  = tms9918->vram.bytes;
  const uint8_t* names = vram + (tall ? ((uint32_t)(r2 & 0x0C) << 10) | 0x700 : (uint32_t)(r2 & 0x0E) << 10);
  const uint32_t lock  = (TMS_REGISTER(tms9918, TMS_REG_0) & PICO9918_SMS_R0_VLOCK) ? 24 : GRAPHICS_NUM_COLS;

  uint32_t row = y + tms9918->sms.vscroll;
  if (tall)
    row &= 0xFF;
  else
    while (row >= SMS_NAME_ROWS * 8) row -= SMS_NAME_ROWS * 8;

  const uint16_t* rowNames = (const uint16_t*)(const void*)(names + ((row >> 3) << 6));
  uint32_t col             = 0u - (scroll >> 3);

  for (uint32_t i = 0; i < GRAPHICS_NUM_COLS; ++i, ++col)
  {
    if (i == lock)
    {
      row      = y;
      rowNames = (const uint16_t*)(const void*)(names + ((row >> 3) << 6));
    }

    const uint32_t name = rowNames[col & 31];
    const uint32_t fine = ((name & 0x400) ? ~row : row) & 7;
    const uint32_t pal  = (name & 0x800) ? 0x30303030 : 0x20202020;
    uint32_t planes     = *(const uint32_t*)(const void*)(vram + ((name & 0x1FF) << 5) + (fine << 2));
    uint32_t left = 0, right = 0;

    if (planes)
    {
      planes = planarToPixels(planes);
      left   = (planes >> 4) & SMS_NIBBLES;
      right  = planes & SMS_NIBBLES;
      if (name & 0x200)
      {
        planes = left;
        left   = right;
        right  = planes;
      }
      else
      {
        left  = leftmostFirst(left);
        right = leftmostFirst(right);
      }
      if (name & 0x1000) over[(i + SMS_BIT_X / 8) ^ 3] = (uint8_t)((solidBits(left) << 4) | solidBits(right));
    }
    *out++ = left | pal;
    *out++ = right | pal;
  }
}

/** \brief 32 of a line of bits from bit \p x */
static inline uint32_t bitsAt(const uint32_t* bits, uint32_t x)
{
  const uint32_t shift = x & 31;
  bits += x >> 5;
  return (bits[0] << shift) | ((bits[1] >> 1) >> (31 - shift));
}

/** \brief list the sprites on the line below \p above. Returns how many, one past SMS_LINE_SPR for too many */
static inline uint32_t spritesOn(const uint8_t* table, uint32_t above, uint32_t size, bool tall, uint8_t* list)
{
  const uint32_t last = tall ? 0x100 : SMS_LAST_SPR;
  uint32_t found      = 0;

  for (uint32_t i = 0; i < SMS_SPRITES; ++i)
  {
    const uint32_t top = table[i];
    if (top == last) break;
    if (((above - top) & 0xFF) >= size) continue;
    if (found == SMS_LINE_SPR) return found + 1;
    list[found++] = (uint8_t)i;
  }
  return found;
}

/** \brief two pixels as four */
static inline uint32_t doubled(uint32_t pair)
{
  return ((pair | (pair << 8)) & 0x00FF00FF) * 0x0101;
}

/**
 * \brief draw the pixels of \p left and \p right that \p draw has a bit for, leftmost in its top bit
 *
 * TRAP: a word with nothing to draw can be outside the line, so it is not touched at all.
 * TRAP: a call, as inlined it runs the RP2040 out of registers and costs the whole sprite loop
 */
static PICO9918_NOINLINE void __time_critical_func(drawEight)(uint8_t* at, uint32_t draw, uint32_t left,
                                                              uint32_t right)
{
  const uint32_t skip  = (uint32_t)(uintptr_t)at & 3;
  const uint32_t shift = skip * 8;
  uint32_t* out        = (uint32_t*)(void*)(at - skip);

  draw >>= skip;
  uint32_t mask = pico9918_nibble_mask[draw >> 28];
  if (mask) out[0] ^= (out[0] ^ (left << shift)) & mask;

  /* TRAP: two shifts, as shift can be 0 and a shift by 32 is undefined */
  mask = pico9918_nibble_mask[(draw >> 24) & 0x0F];
  if (mask) out[1] ^= (out[1] ^ (((left >> 1) >> (31 - shift)) | (right << shift))) & mask;

  mask = pico9918_nibble_mask[(draw >> 20) & 0x0F];
  if (mask) out[2] ^= (out[2] ^ ((right >> 1) >> (31 - shift))) & mask;
}

/** \brief draw line \p y's sprites, first in the table on top. Returns the overflow and collision flags */
static inline uint8_t sprites(PICO9918_INST_ARG uint32_t y, uint32_t fine, bool tall, const uint32_t* over,
                              uint8_t* pixels)
{
  const uint8_t r1     = TMS_REGISTER(tms9918, TMS_REG_1);
  const uint8_t* vram  = tms9918->vram.bytes;
  const uint8_t* table = vram + ((uint32_t)(TMS_REGISTER(tms9918, TMS_REG_SPRITE_ATTR_TABLE) & 0x7E) << 7);
  const uint8_t* patt  = vram + ((uint32_t)(TMS_REGISTER(tms9918, TMS_REG_SPRITE_PATT_TABLE) & 4) << 11);
  const uint32_t mag   = r1 & TMS_R1_SPRITE_MAG2;
  const uint32_t tile  = (r1 & TMS_R1_SPRITE_16) ? 0xFE : 0xFF;
  const uint32_t size  = ((r1 & TMS_R1_SPRITE_16) ? 16u : 8u) << mag;
  const int32_t early  = TMS_REGISTER(tms9918, TMS_REG_0) & PICO9918_SMS_R0_EC;

  uint32_t used[SMS_BIT_WORDS] = {0};
  uint8_t list[SMS_LINE_SPR];
  const uint32_t found = spritesOn(table, y - 1, size, tall, list);
  uint8_t flags        = (found > SMS_LINE_SPR) ? PICO9918_SR0_5S : 0;

  for (uint32_t n = 0; n < found && n < SMS_LINE_SPR; ++n)
  {
    const uint32_t i     = list[n];
    const uint32_t line  = ((y - 1 - table[i]) & 0xFF) >> mag;
    const uint8_t* entry = table + 0x80 + (i << 1);
    const uint32_t plane = *(const uint32_t*)(const void*)(patt + ((entry[1] & tile) << 5) + (line << 2));
    if (!plane) continue;

    uint32_t solid = plane | (plane >> 16);
    solid          = (solid | (solid >> 8)) & 0xFF;
    if (mag)
    {
      solid = (solid | (solid << 4)) & 0x0F0F;
      solid = (solid | (solid << 2)) & 0x3333;
      solid = (solid | (solid << 1)) & 0x5555;
      solid = (solid | (solid << 1)) << 16;
    }
    else
      solid <<= 24;

    const int32_t x = (int32_t)entry[0] - early;
    if (x < 0)
      solid &= ~0u >> -x;
    else if (x > TMS9918_PIXELS_X - 32)
      solid &= ~0u << (x - (TMS9918_PIXELS_X - 32));

    const uint32_t at    = (uint32_t)(x + SMS_BIT_X);
    const uint32_t taken = bitsAt(used, at);
    if (solid & taken) flags |= PICO9918_SR0_COLLISION;
    used[at >> 5] |= solid >> (at & 31);
    used[(at >> 5) + 1] |= (solid << 1) << (31 - (at & 31));

    uint32_t draw = solid & ~taken & ~bitsAt(over, at - fine);

    const uint32_t eight = leftmostFirst(planarToPixels(plane));
    const uint32_t left = ((eight >> 4) & SMS_NIBBLES) | 0x30303030, right = (eight & SMS_NIBBLES) | 0x30303030;

    PICO9918_REALIGN_WAIT(PICO9918_REALIGN);

    if (mag)
    {
      drawEight(pixels + x, draw & 0xFF000000, doubled(left & 0xFFFF), doubled(left >> 16));
      drawEight(pixels + x + 8, draw << 8, doubled(right & 0xFFFF), doubled(right >> 16));
    }
    else
      drawEight(pixels + x, draw, left, right);
  }
  return flags;
}

/** \brief render Mode 4's line \p y over the backdrop \p pixels holds. Returns the status flags */
uint8_t __time_critical_func(pico9918_sms_scan_line)(PICO9918_INST_ARG uint32_t y, uint8_t* pixels)
{
  const uint8_t r0        = TMS_REGISTER(tms9918, TMS_REG_0);
  const bool tall         = pico9918_v_pixels_impl(PICO9918_INST_ONLY) != 192;
  const uint32_t scroll   = ((r0 & PICO9918_SMS_R0_HLOCK) && y < 16) ? 0 : tms9918->sms.hscroll;
  const uint32_t fine     = scroll & 7;
  const uint32_t backdrop = *(const uint32_t*)PICO9918_ASSUME_ALIGNED(pixels, 4);
  uint32_t over[SMS_BIT_WORDS] = {0};
  uint8_t flags                = 0;

  if (PICO9918_DRAWS(tms9918, PICO9918_SUPPRESS_TILE1))
  {
    uint8_t* layer = tms9918->tileLayer1Buffer;
    background(PICO9918_INST y, scroll, tall, (uint8_t*)over, (uint32_t*)PICO9918_ASSUME_ALIGNED(layer, 4));

    /* the fine scroll uncovers the backdrop, which the line already holds */
    PICO9918_REALIGN_START(PICO9918_REALIGN, pixels + fine, layer, TMS9918_PIXELS_X - fine);
  }
  if (PICO9918_DRAWS(tms9918, PICO9918_SUPPRESS_SPRITES)) flags = sprites(PICO9918_INST y, fine, tall, over, pixels);

  if (r0 & PICO9918_SMS_R0_LEFT)
  {
    PICO9918_REALIGN_WAIT(PICO9918_REALIGN);
    uint32_t* words = (uint32_t*)PICO9918_ASSUME_ALIGNED(pixels, 4);
    words[0]        = backdrop;
    words[1]        = backdrop;
  }
  return flags;
}

#endif
