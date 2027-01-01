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

/** \brief a pattern nibble as four pixels, leftmost first in memory, and its mirror */
static const uint32_t spread[2][16] = {
  {0x00000000, 0x01000000, 0x00010000, 0x01010000, 0x00000100, 0x01000100, 0x00010100, 0x01010100,
   0x00000001, 0x01000001, 0x00010001, 0x01010001, 0x00000101, 0x01000101, 0x00010101, 0x01010101},
  {0x00000000, 0x00000001, 0x00000100, 0x00000101, 0x00010000, 0x00010001, 0x00010100, 0x00010101,
   0x01000000, 0x01000001, 0x01000100, 0x01000101, 0x01010000, 0x01010001, 0x01010100, 0x01010101},
};

/** \brief four pixels from the low nibble of each of a pattern row's four planes */
static inline uint32_t fourPixels(const uint32_t* table, uint32_t planes)
{
  return table[planes & 0x0F] | (table[(planes >> 8) & 0x0F] << 1) | (table[(planes >> 16) & 0x0F] << 2) |
         (table[(planes >> 24) & 0x0F] << 3);
}

/** \brief set register \p reg */
static void __time_critical_func(writeReg)(PICO9918_INST_ARG uint8_t reg, uint8_t value)
{
  tms9918->unlockCount = 0;
  if (reg > SMS_LAST_REG) return;

  TMS_REGISTER(tms9918, reg) = value;
  if (reg == TMS_REG_0)
    TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_SELECT) = (value & PICO9918_SMS_R0_M4) ? SMS_BACKDROP : 0;
  if (reg <= TMS_REG_1) pico9918_write_reconcile_int_impl(PICO9918_INST_ONLY);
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

  /* the F18A unlock's own register number, which no Master System program writes */
  if (data == (0x80 | PICO9918_REG_UNLOCK))
  {
    pico9918_write_reg_value_impl(PICO9918_INST data, tms9918->regWriteStage0Value);
    return;
  }

  /* R#47's data port bit sends data writes to colour RAM */
  TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_CONTROL) = (data >= 0xC0) ? PICO9918_R47_DATA_PORT : 0;

  if (data < 0x40)
  {
    tms9918->readAheadBuffer = tms9918->vram.bytes[tms9918->currentAddress & VRAM_MASK];
    ++tms9918->currentAddress;
  }
  else if ((data & 0xC0) == 0x80)
    writeReg(PICO9918_INST data & 0x0F, tms9918->regWriteStage0Value);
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

/** \brief the host read the status: both interrupts clear, and colour RAM stays selected */
void __time_critical_func(pico9918_sms_status_read)(PICO9918_INST_ARG uint8_t value)
{
  tms9918->regWriteStage = 0;
  TMS_STATUS(tms9918, PICO9918_SR_IDENT) &= (uint8_t)~PICO9918_SR1_HF;
  pico9918_status_read_core(PICO9918_INST PICO9918_SR_STATUS, value);
  pico9918_frame_sync_int_impl(PICO9918_INST_ONLY);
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

/**
 * \brief draw line \p y's background. Returns a bit per column, leftmost in bit 0, set where its
 *        tile goes over the sprites
 */
static inline uint32_t background(PICO9918_INST_ARG uint32_t y, uint32_t scroll, bool tall, uint8_t* pixels)
{
  const uint8_t r0  = TMS_REGISTER(tms9918, TMS_REG_0);
  const uint8_t r2  = TMS_REGISTER(tms9918, TMS_REG_NAME_TABLE);
  const uint8_t* vram = tms9918->vram.bytes;
  const uint8_t* names = vram + (tall ? ((uint32_t)(r2 & 0x0C) << 10) | 0x700 : (uint32_t)(r2 & 0x0E) << 10);

  uint32_t row = y + tms9918->sms.vscroll;
  if (tall)
    row &= 0xFF;
  else
    while (row >= SMS_NAME_ROWS * 8) row -= SMS_NAME_ROWS * 8;

  /* the fine scroll uncovers the backdrop, which the line already holds */
  const uint32_t shift = (scroll & 3) * 8;
  uint32_t* out        = (uint32_t*)PICO9918_ASSUME_ALIGNED(pixels, 4) + ((scroll >> 2) & 1);
  uint32_t carry       = *out & ((1u << shift) - 1);
  uint32_t over        = 0;
  uint32_t col         = (0u - (scroll >> 3)) & 31;

  for (uint32_t i = 0; i < GRAPHICS_NUM_COLS; ++i, col = (col + 1) & 31)
  {
    if (i == 24 && (r0 & PICO9918_SMS_R0_VLOCK)) row = y;

    const uint32_t name  = ((const uint16_t*)(const void*)(names + ((row >> 3) << 6)))[col];
    const uint32_t* tab  = spread[(name >> 9) & 1];
    const uint32_t fine  = (name & 0x400) ? ~row & 7 : row & 7;
    const uint32_t pal   = (name & 0x800) ? 0x30303030 : 0x20202020;
    const uint32_t plane = *(const uint32_t*)(const void*)(vram + ((name & 0x1FF) << 5) + (fine << 2));
    uint32_t left = pal, right = pal;

    over |= ((name >> 12) & 1) << i;
    if (plane)
    {
      const uint32_t high = fourPixels(tab, plane >> 4), low = fourPixels(tab, plane);
      const bool flip = (name & 0x200) != 0;
      left |= flip ? low : high;
      right |= flip ? high : low;
    }

    /* TRAP: two shifts, as shift can be 0 and a shift by 32 is undefined */
    *out++ = carry | (left << shift);
    carry  = (left >> 1) >> (31 - shift);
    *out++ = carry | (right << shift);
    carry  = (right >> 1) >> (31 - shift);
  }
  return over;
}

/** \brief the 32 pixels from \p x in a line of bits, leftmost in the top bit */
static inline uint32_t bitsAt(const uint32_t* bits, uint32_t x)
{
  const uint32_t shift = x & 31;
  bits += x >> 5;
  return (bits[0] << shift) | ((bits[1] >> 1) >> (31 - shift));
}

/** \brief draw line \p y's sprites, first in the table on top. Returns the overflow and collision flags */
static inline uint8_t sprites(PICO9918_INST_ARG uint32_t y, uint32_t scroll, bool tall, uint32_t over, uint8_t* pixels)
{
  const uint8_t r1     = TMS_REGISTER(tms9918, TMS_REG_1);
  const uint8_t* vram  = tms9918->vram.bytes;
  const uint8_t* table = vram + ((uint32_t)(TMS_REGISTER(tms9918, TMS_REG_SPRITE_ATTR_TABLE) & 0x7E) << 7);
  const uint8_t* patt  = vram + ((uint32_t)(TMS_REGISTER(tms9918, TMS_REG_SPRITE_PATT_TABLE) & 4) << 11);
  const uint32_t mag   = r1 & TMS_R1_SPRITE_MAG2;
  const uint32_t tile  = (r1 & TMS_R1_SPRITE_16) ? 0xFE : 0xFF;
  const uint32_t size  = ((r1 & TMS_R1_SPRITE_16) ? 16u : 8u) << mag;
  const int32_t early  = TMS_REGISTER(tms9918, TMS_REG_0) & PICO9918_SMS_R0_EC;

  uint32_t used[TMS9918_PIXELS_X / 32 + 1] = {0};
  uint32_t found                           = 0;
  uint8_t flags                            = 0;

  for (uint32_t i = 0; i < SMS_SPRITES; ++i)
  {
    const uint32_t top = table[i];
    if (top == SMS_LAST_SPR && !tall) break;

    uint32_t line = (y - 1 - top) & 0xFF;
    if (line >= size) continue;
    if (++found > SMS_LINE_SPR) return flags | PICO9918_SR0_5S;

    line >>= mag;
    const uint8_t* entry = table + 0x80 + (i << 1);
    const uint32_t plane = *(const uint32_t*)(const void*)(patt + ((entry[1] & tile) << 5) + (line << 2));
    if (!plane) continue;

    const uint32_t colours[2] = {fourPixels(spread[0], plane >> 4) | 0x30303030,
                                 fourPixels(spread[0], plane) | 0x30303030};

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

    int32_t x     = (int32_t)entry[0] - early;
    uint32_t from = 0;
    if (x < 0)
    {
      from = (uint32_t)-x;
      solid <<= from;
      x = 0;
    }
    else if (x > TMS9918_PIXELS_X - 32)
      solid &= ~0u << (x - (TMS9918_PIXELS_X - 32));

    const uint32_t taken = bitsAt(used, (uint32_t)x);
    if (solid & taken) flags |= PICO9918_SR0_COLLISION;
    used[x >> 5] |= solid >> (x & 31);
    used[(x >> 5) + 1] |= (solid << 1) << (31 - (x & 31));

    uint32_t behind = 0;
    if (over)
    {
      const uint32_t at   = (uint32_t)x + 8 - (scroll & 7);
      const uint32_t cols = (at < 8) ? over << 1 : over >> ((at >> 3) - 1);
      behind = (((cols & 1) ? 0xFF000000 : 0) | ((cols & 2) ? 0xFF0000 : 0) | ((cols & 4) ? 0xFF00 : 0)) << (at & 7);
    }

    uint8_t* out = pixels + x;
    for (uint32_t draw = solid & ~taken; draw; draw <<= 1, behind <<= 1, ++out, ++from)
    {
      if (!(draw & 0x80000000) || ((behind & 0x80000000) && (*out & 0x0F))) continue;
      *out = ((const uint8_t*)colours)[from >> mag];
    }
  }
  return flags;
}

/** \brief render Mode 4's line \p y over the backdrop \p pixels holds. Returns the status flags */
uint8_t __time_critical_func(pico9918_sms_scan_line)(PICO9918_INST_ARG uint32_t y, uint8_t* pixels)
{
  const uint8_t r0        = TMS_REGISTER(tms9918, TMS_REG_0);
  const bool tall         = pico9918_sms_lines(PICO9918_INST_ONLY) != 192;
  const uint32_t scroll   = ((r0 & PICO9918_SMS_R0_HLOCK) && y < 16) ? 0 : tms9918->sms.hscroll;
  const uint32_t backdrop = *(const uint32_t*)PICO9918_ASSUME_ALIGNED(pixels, 4);
  uint32_t over           = 0;
  uint8_t flags           = 0;

  if (PICO9918_DRAWS(tms9918, PICO9918_SUPPRESS_TILE1)) over = background(PICO9918_INST y, scroll, tall, pixels);
  if (PICO9918_DRAWS(tms9918, PICO9918_SUPPRESS_SPRITES)) flags = sprites(PICO9918_INST y, scroll, tall, over, pixels);

  if (r0 & PICO9918_SMS_R0_LEFT)
  {
    uint32_t* words = (uint32_t*)PICO9918_ASSUME_ALIGNED(pixels, 4);
    words[0]        = backdrop;
    words[1]        = backdrop;
  }
  return flags;
}

#endif
