/**
 * \file
 * \brief pico9918-core - the SMS base: ports, colour RAM, Mode 4 and the line interrupt
 *
 * Copyright (c) 2027 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Everything is written through the host ports as a Master System would write it. Expected
 * values come from Charles MacDonald's Sega Master System VDP documentation.
 */

#include "impl/pico9918_priv.h"
#include "pico9918_config.h"
#include "pico9918_frame.h"

#include <stdio.h>
#include <string.h>

#define NAMES 0x3800u
#define SAT   0x3F00u

#define HFLIP 0x0200
#define VFLIP 0x0400
#define PAL1  0x0800
#define OVER  0x1000

static int failures;
static const char* scope = "";

static void check(const char* what, unsigned want, unsigned got)
{
  if (want == got) return;
  ++failures;
  printf("  FAIL %s %s: want %02x got %02x\n", scope, what, want, got);
}

static void ctrl(uint8_t first, uint8_t second)
{
  pico9918_write_addr(PICO9918_INST first);
  pico9918_write_addr(PICO9918_INST second);
}

static void reg(uint8_t r, uint8_t v)
{
  ctrl(v, (uint8_t)(0x80 | r));
}

static void vpoke(uint32_t a, uint8_t d)
{
  ctrl((uint8_t)a, (uint8_t)(0x40 | (a >> 8)));
  pico9918_write_data(PICO9918_INST d);
}

static void name(unsigned row, unsigned col, unsigned value)
{
  vpoke(NAMES + row * 64 + col * 2, (uint8_t)value);
  vpoke(NAMES + row * 64 + col * 2 + 1, (uint8_t)(value >> 8));
}

static void sprite(unsigned i, uint8_t y, uint8_t x, uint8_t tile)
{
  vpoke(SAT + i, y);
  vpoke(SAT + 0x80 + i * 2, x);
  vpoke(SAT + 0x81 + i * 2, tile);
}

/** \brief line \p y as the frame module draws it, from the frame's first line on */
static const uint8_t* lineAt(unsigned y)
{
  static PICO9918_PIXEL_T pixels[1024];
  pico9918_frame_display_t display        = {480, false, 2, 240};
  const pico9918_scanline_params_t params = {640, 240, false, false};
  const pico9918_frame_geometry_t g       = pico9918_frame_end(PICO9918_INST 20.0f, 60.0f, &display);

  for (unsigned i = 0; i <= g.vBorder + y; ++i) pico9918_frame_scanline(PICO9918_INST (uint16_t)i, &params, pixels);
  return pico9918_line_source(PICO9918_INST_ONLY);
}

/** \brief Mode 4, blank. Tile 1 is colours 1 to 8 left to right on every row; tile 2's rows are its row + 1 */
static void setup(const char* what)
{
  scope = what;
  pico9918_reset(PICO9918_INST_ONLY);
  memset(tms9918->vram.bytes, 0, BASE_VRAM_SIZE);
  reg(0, 0x04);
  reg(1, 0x40);
  reg(2, 0xFF);
  reg(5, 0xFF);
  reg(6, 0xFB);
  reg(7, 0x05);
  vpoke(SAT, 0xD0);
  for (unsigned row = 0; row < 8; ++row)
  {
    static const uint8_t ramp[4] = {0xAA, 0x66, 0x1E, 0x01};
    for (unsigned p = 0; p < 4; ++p)
    {
      vpoke(32 + row * 4 + p, ramp[p]);
      vpoke(64 + row * 4 + p, ((row + 1) >> p) & 1 ? 0xFF : 0x00);
    }
  }
}

static void ports(void)
{
  setup("ports");

  /* --BBGGRR, two bits a channel, widened to four */
  ctrl(3, 0xC0);
  pico9918_write_data(PICO9918_INST 0x1B);
  (void)pico9918_read_status(PICO9918_INST_ONLY);
  pico9918_write_data(PICO9918_INST 0x3F);
  check("colour RAM 3", __builtin_bswap16(0x0FA5), PICO9918_PRAM(tms9918)[32 + 3]);
  check("colour RAM 4, after a status read", __builtin_bswap16(0x0FFF), PICO9918_PRAM(tms9918)[32 + 4]);

  ctrl(0xFF, 0x7F);
  pico9918_write_data(PICO9918_INST 0x12);
  pico9918_write_data(PICO9918_INST 0x34);
  check("VRAM 3FFF", 0x12, tms9918->vram.bytes[0x3FFF]);
  check("the address wraps to 0", 0x34, tms9918->vram.bytes[0]);

  vpoke(0x1000, 0xA1);
  vpoke(0x1001, 0xA2);
  ctrl(0x00, 0x10);
  check("first read", 0xA1, pico9918_read_data(PICO9918_INST_ONLY));
  check("second read", 0xA2, pico9918_read_data(PICO9918_INST_ONLY));

  reg(0x0B, 0x77);
  check("there is no register 11", 0, TMS_REGISTER(tms9918, 11));
}

static void background(void)
{
  setup("background");
  name(0, 0, 1);
  name(0, 1, 1 | HFLIP);
  name(0, 2, 2 | PAL1);
  name(0, 3, 2 | VFLIP);
  const uint8_t* line = lineAt(2);
  check("leftmost pixel", 0x21, line[0]);
  check("rightmost pixel", 0x28, line[7]);
  check("flipped leftmost", 0x28, line[8]);
  check("flipped rightmost", 0x21, line[15]);
  check("second palette, row 2", 0x33, line[16]);
  check("vertically flipped row 2", 0x26, line[24]);

  reg(8, 11);
  line = lineAt(2);
  check("scrolled right 11: the backdrop is uncovered", 0x35, line[2]);
  check("scrolled right 11", 0x21, line[11]);

  reg(0, 0x04 | PICO9918_SMS_R0_HLOCK);
  check("the top two rows do not scroll", 0x21, lineAt(2)[0]);
  reg(0, 0x04 | PICO9918_SMS_R0_LEFT);
  check("the left column shows the backdrop", 0x35, lineAt(2)[7]);

  reg(0, 0x04);
  reg(8, 0);
  reg(9, 224 - 8);
  name(0, 30, 2);
  check("scrolled down 8", 0x23, lineAt(10)[16] & 0x2F);
  check("scrolled columns leave row 0", 0x20, lineAt(2)[240]);
  reg(0, 0x04 | PICO9918_SMS_R0_VLOCK);
  check("columns 24-31 do not scroll", 0x23, lineAt(2)[240]);
}

static void sprites(void)
{
  setup("sprites");
  sprite(0, 9, 40, 1);
  sprite(1, 9, 44, 2);
  sprite(2, 0xD0, 0, 0);
  const uint8_t* line = lineAt(10);
  check("leftmost pixel", 0x31, line[40]);
  check("the first sprite is on top", 0x35, line[44]);
  check("the second shows past it", 0x31, line[48]);
  check("collision", PICO9918_SR0_COLLISION, pico9918_read_status(PICO9918_INST_ONLY) & 0x60);
  check("unused status bits", 0x1F, pico9918_read_status(PICO9918_INST_ONLY) & 0x1F);

  name(1, 5, 1 | OVER);
  check("a priority tile covers a sprite", 0x21, lineAt(10)[40]);
  name(1, 5, OVER);
  check("its colour 0 does not", 0x31, lineAt(10)[40]);

  reg(0, 0x04 | PICO9918_SMS_R0_EC);
  check("shifted left 8", 0x31, lineAt(10)[32]);
  reg(0, 0x04);
  reg(1, 0x41);
  check("zoomed", 0x32, lineAt(13)[43]);

  reg(1, 0x40);
  (void)pico9918_read_status(PICO9918_INST_ONLY);
  for (unsigned i = 0; i < 9; ++i) sprite(i, 9, (uint8_t)(i * 16), 1);
  sprite(9, 0xD0, 0, 0);
  line = lineAt(10);
  check("the eighth shows", 0x31, line[7 * 16]);
  check("the ninth does not", 0x20, line[8 * 16]);
  check("overflow", PICO9918_SR0_5S, pico9918_read_status(PICO9918_INST_ONLY) & 0x60);
}

static void interrupts(void)
{
  setup("line interrupt");
  reg(10, 7);
  reg(0, 0x04 | TMS_R0_INT_SCANLINE);
  (void)lineAt(6);
  check("not by line 6", 0, pico9918_interrupt_status(PICO9918_INST_ONLY));
  (void)lineAt(7);
  check("on line 7", 1, pico9918_interrupt_status(PICO9918_INST_ONLY));
  (void)pico9918_read_status(PICO9918_INST_ONLY);
  check("a status read clears it", 0, pico9918_interrupt_status(PICO9918_INST_ONLY));
}

static void heights(void)
{
  setup("height");
  check("192", 192, (unsigned)pico9918_sms_lines(PICO9918_INST_ONLY));
  reg(0, 0x06);
  reg(1, 0x50);
  check("224", 224, (unsigned)pico9918_sms_lines(PICO9918_INST_ONLY));
  reg(1, 0x48);
  check("240", 240, (unsigned)pico9918_sms_lines(PICO9918_INST_ONLY));
  reg(1, 0x58);
  check("both bits", 192, (unsigned)pico9918_sms_lines(PICO9918_INST_ONLY));

  /* the TMS9918A's own modes keep its palette entries */
  reg(0, 0x00);
  reg(1, 0x40);
  reg(7, 0xF4);
  check("graphics I backdrop", 0x04, lineAt(0)[0]);

  ctrl(0x1C, 0x80 | PICO9918_REG_UNLOCK);
  ctrl(0x1C, 0x80 | PICO9918_REG_UNLOCK);
  check("the F18A still unlocks", 1, pico9918_unlocked(PICO9918_INST_ONLY));
  ctrl(0x00, 0x80 | PICO9918_REG_UNLOCK);
}

/** \brief a saved choice of the SMS base has to come back at the next boot */
static void stored(void)
{
  scope = "stored settings";
  uint8_t config[PICO9918_CONFIG_BYTES];
  pico9918_config_defaults(config);
  config[PICO9918_CONF_VDP_BASE] = PICO9918_BASE_SMS;
  pico9918_config_prepare_save(config, 0x10);
  (void)pico9918_config_validate(config, 0x10);
  check("the base", PICO9918_BASE_SMS, config[PICO9918_CONF_VDP_BASE]);

  for (uint8_t base = PICO9918_BASE_V9958; base <= PICO9918_BASE_SMS + 1; base += 2)
  {
#if PICO9918_V9958_BASE
    if (base == PICO9918_BASE_V9958) continue;
#endif
    config[PICO9918_CONF_VDP_BASE] = base;
    check("a base there is not is worth saving", 1, pico9918_config_validate(config, 0x10));
    check("a base there is not", PICO9918_BASE_TMS9918, config[PICO9918_CONF_VDP_BASE]);
  }
}

int main(void)
{
  pico9918_init();
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE] = PICO9918_BASE_SMS;
  pico9918_config_apply_now(PICO9918_INST true);
  if (tms9918->vdpBase != PICO9918_BASE_SMS)
  {
    printf("FAIL the SMS base was not selected\n");
    return 1;
  }

  ports();
  background();
  sprites();
  interrupts();
  heights();
  stored();

  printf(failures ? "sms: %d FAILED\n" : "sms: all passed\n", failures);
  return failures != 0;
}
