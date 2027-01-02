/**
 * \file
 * \brief pico9918-core - V9938 sprites, and the frame's status flags
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Tables and registers are written through the host ports as an MSX would write them,
 * then single scanlines are rendered and checked pixel by pixel. Expected values come from
 * the V9938 Technical Data Book's sprite chapter, and from openMSX where the book is silent.
 * A sprite at Y shows its first row on display line Y + 1.
 */

#include "impl/pico9918_priv.h"
#include "pico9918_config.h"
#include "pico9918_frame.h"

#include <stdio.h>
#include <string.h>

#define G1 0x00
#define G2 0x02
#define G3 0x04
#define G4 0x06
#define G5 0x08
#define G6 0x0A
#define G7 0x0E

#define ATTR2  0x1F600u
#define COLOR2 0x1F400u
#define PATT2  0x1F800u
#define ATTR1  0x11B00u
#define PATT1  0x11800u

#define EC 0x80
#define CC 0x40
#define IC 0x20

static int failures;
static const char* scope = "";
static uint8_t lineStatus;

static void check(const char* what, unsigned want, unsigned got)
{
  if (want == got) return;
  ++failures;
  printf("  FAIL %s %s: want %02x got %02x\n", scope, what, want, got);
}

static void checkAt(const char* what, unsigned y, unsigned x, unsigned want, unsigned got)
{
  char buf[80];
  snprintf(buf, sizeof(buf), "%s y%u x%u", what, y, x);
  check(buf, want, got);
}

static void reg(uint8_t r, uint8_t v)
{
  pico9918_write_port(PICO9918_INST 1, v);
  pico9918_write_port(PICO9918_INST 1, (uint8_t)(0x80 | r));
}

static uint8_t status(uint8_t s)
{
  reg(15, s);
  const uint8_t v = pico9918_read_port(PICO9918_INST 1);
  reg(15, 0);
  return v;
}

static void vpoke(uint32_t a, uint8_t d)
{
  reg(14, (uint8_t)(a >> 14));
  pico9918_write_port(PICO9918_INST 1, (uint8_t)a);
  pico9918_write_port(PICO9918_INST 1, (uint8_t)(0x40 | ((a >> 8) & 0x3F)));
  pico9918_write_port(PICO9918_INST 0, d);
}

static const uint8_t* line(unsigned y)
{
  lineStatus = pico9918_scan_line(PICO9918_INST (uint16_t)y);
  return pico9918_line_source(PICO9918_INST_ONLY);
}

static void setup(const char* name, uint8_t r0, uint8_t r1)
{
  scope = name;
  memset(tms9918->vram.bytes, 0, PICO9918_VRAM_BYTES);
  reg(0, r0);
  reg(1, (uint8_t)(0x40 | r1));
  reg(2, 0x1F);
  reg(7, 0);
  reg(8, 0);
  reg(23, 0);
  reg(25, 0);
  reg(26, 0);
  reg(27, 0);
  status(0);
  status(5);
  if (r0 & 0x0C)
  {
    reg(5, 0xEF);
    reg(11, 3);
    reg(6, 0x3F);
  }
  else
  {
    reg(5, 0x36);
    reg(11, 2);
    reg(6, 0x23);
  }
}

static void spr2(unsigned n, uint8_t y, uint8_t x, uint8_t pat, uint8_t color)
{
  vpoke(ATTR2 + 4 * n, y);
  vpoke(ATTR2 + 4 * n + 1, x);
  vpoke(ATTR2 + 4 * n + 2, pat);
  for (unsigned r = 0; r < 16; ++r) vpoke(COLOR2 + 16 * n + r, color);
}

static void end2(unsigned n)
{
  vpoke(ATTR2 + 4 * n, 216);
}

static void patt2(unsigned idx, unsigned row, uint8_t bits)
{
  vpoke(PATT2 + 8 * idx + row, bits);
}

static void spr1(unsigned n, uint8_t y, uint8_t x, uint8_t pat, uint8_t color)
{
  vpoke(ATTR1 + 4 * n, y);
  vpoke(ATTR1 + 4 * n + 1, x);
  vpoke(ATTR1 + 4 * n + 2, pat);
  vpoke(ATTR1 + 4 * n + 3, color);
}

static void patt1(unsigned idx, unsigned row, uint8_t bits)
{
  vpoke(PATT1 + 8 * idx + row, bits);
}

static void span(const char* what, const uint8_t* l, unsigned y, unsigned x0, unsigned x1, unsigned want)
{
  for (unsigned x = x0; x <= x1; ++x) checkAt(what, y, x, want, l[x]);
}

static void perLineColour(void)
{
  setup("G4 colour table", G4, 0);
  spr2(0, 9, 20, 0, 0);
  for (unsigned r = 0; r < 8; ++r)
  {
    vpoke(COLOR2 + r, (uint8_t)(1 + r));
    patt2(0, r, 0xF0);
  }
  end2(1);

  check("above", 0, line(9)[20]);
  for (unsigned r = 0; r < 8; ++r)
  {
    const uint8_t* l = line(10 + r);
    checkAt("left", 10 + r, 19, 0, l[19]);
    span("row", l, 10 + r, 20, 23, 1 + r);
    checkAt("right", 10 + r, 24, 0, l[24]);
  }
  check("below", 0, line(18)[20]);
  check("terminator number", 1, lineStatus);
}

static void ninthSprite(void)
{
  setup("G4 nine", G4, 0);
  patt2(0, 0, 0x80);
  for (unsigned n = 0; n < 10; ++n) spr2(n, 49, (uint8_t)(10 * n), 0, (uint8_t)(n + 1));
  end2(10);

  const uint8_t* l = line(50);
  for (unsigned n = 0; n < 8; ++n) checkAt("shown", 50, 10 * n, n + 1, l[10 * n]);
  checkAt("ninth hidden", 50, 80, 0, l[80]);
  checkAt("tenth hidden", 50, 90, 0, l[90]);
  check("9th flag and number", PICO9918_SR0_5S | 8, lineStatus);

  pico9918_frame_update_interrupts(PICO9918_INST lineStatus);
  check("S#0", PICO9918_SR0_5S | 8, status(0) & 0x7F);
  check("S#0 after read", 31, status(0) & 0x7F);

  end2(0);
  line(50);
  check("Y=216 ends the list", 0, lineStatus);
  check("Y=216 hides the rest", 0, line(50)[0]);
}

static void earlyClock(void)
{
  setup("G4 EC", G4, 0);
  spr2(0, 9, 34, 0, EC | 5);
  vpoke(COLOR2 + 1, 6);
  patt2(0, 0, 0xFF);
  patt2(0, 1, 0xFF);
  spr2(1, 19, 26, 0, EC | 7);
  end2(2);

  const uint8_t* l = line(10);
  checkAt("before", 10, 1, 0, l[1]);
  span("shifted", l, 10, 2, 9, 5);
  checkAt("after", 10, 10, 0, l[10]);
  checkAt("not at X", 10, 34, 0, l[34]);

  l = line(11);
  span("row 1 has no EC", l, 11, 34, 41, 6);
  checkAt("row 1 not shifted", 11, 2, 0, l[2]);

  l = line(20);
  span("clipped left", l, 20, 0, 1, 7);
  checkAt("clipped end", 20, 2, 0, l[2]);
}

static void orColour(void)
{
  setup("G4 CC", G4, 0);
  patt2(0, 0, 0xF0);
  patt2(1, 0, 0xFF);
  spr2(0, 29, 100, 0, 8);
  spr2(1, 29, 102, 1, CC | 4);
  spr2(2, 29, 96, 1, CC | 2);
  end2(3);

  const uint8_t* l = line(30);
  checkAt("left of all", 30, 95, 0, l[95]);
  span("2 alone", l, 30, 96, 99, 2);
  span("8|2", l, 30, 100, 101, 10);
  span("8|4|2", l, 30, 102, 103, 14);
  span("4 alone", l, 30, 104, 109, 4);
  checkAt("right of all", 30, 110, 0, l[110]);
  check("CC never collides", 3, lineStatus);

  setup("G4 CC leading", G4, 0);
  patt2(1, 0, 0xFF);
  spr2(0, 29, 50, 1, CC | 3);
  spr2(1, 29, 70, 1, 5);
  spr2(2, 29, 74, 1, CC | 2);
  end2(3);
  l = line(30);
  span("leading CC hidden", l, 30, 50, 57, 0);
  span("5 alone", l, 30, 70, 73, 5);
  span("5|2", l, 30, 74, 77, 7);
  span("2 alone", l, 30, 78, 81, 2);
}

static void collision(void)
{
  setup("G4 collision", G4, 0);
  patt2(1, 0, 0xFF);
  spr2(0, 99, 50, 1, 1);
  spr2(1, 99, 53, 1, 2);
  end2(2);

  const uint8_t* l = line(100);
  span("front", l, 100, 50, 57, 1);
  span("behind", l, 100, 58, 60, 2);
  check("flag", PICO9918_SR0_COLLISION | 2, lineStatus);

  pico9918_frame_update_interrupts(PICO9918_INST lineStatus);
  spr2(0, 109, 150, 1, 1);
  spr2(1, 109, 151, 1, 2);
  line(110);
  check("latched flag stops the coordinates", 2, lineStatus);

  check("S#3", 53 + 12, status(3));
  check("S#4", 0xFE, status(4));
  check("S#5", 100 + 7, status(5));
  check("S#6", 0xFC, status(6));
  check("S#3 after S#5", 0, status(3));
  check("S#5 after S#5", 0, status(5));
  check("S#0", PICO9918_SR0_COLLISION, status(0) & PICO9918_SR0_COLLISION);
  check("S#0 cleared", 0, status(0) & PICO9918_SR0_COLLISION);

  line(110);
  check("S#3 second", 151 + 12, status(3));
  check("S#5 second", 110 + 7, status(5));

  setup("G4 collision EC", G4, 0);
  patt2(1, 0, 0xFF);
  spr2(0, 99, 0, 1, 1);
  spr2(1, 99, 30, 1, EC | 2);
  end2(2);
  line(100);
  check("flag", PICO9918_SR0_COLLISION | 2, lineStatus);
  check("S#3 on screen", 0 + 12, status(3));

  setup("G4 collision off screen", G4, 0);
  patt2(1, 0, 0xFF);
  patt2(2, 0, 0xC0);
  spr2(0, 99, 24, 1, EC | 1);
  spr2(1, 99, 26, 2, EC | 2);
  end2(2);
  line(100);
  check("left border never collides", 2, lineStatus);

  setup("G4 IC", G4, 0);
  patt2(1, 0, 0xFF);
  spr2(0, 99, 50, 1, 1);
  spr2(1, 99, 53, 1, IC | 2);
  end2(2);
  l = line(100);
  check("no flag", 2, lineStatus);
  span("still drawn", l, 100, 58, 60, 2);

  setup("G4 colour 0", G4, 0);
  for (unsigned x = 0; x < 128; ++x) vpoke(100 * 128 + x, 0x77);
  patt2(1, 0, 0xFF);
  spr2(0, 99, 50, 1, 0);
  spr2(1, 99, 53, 1, 2);
  end2(2);
  l = line(100);
  check("TP=0 colour 0 never collides", 2, lineStatus);
  span("TP=0 colour 0 transparent", l, 100, 50, 52, 7);
  span("TP=0 the other drawn", l, 100, 53, 60, 2);
  reg(8, 0x20);
  l = line(100);
  check("TP=1 colour 0 collides", PICO9918_SR0_COLLISION | 2, lineStatus);
  span("TP=1 colour 0 drawn", l, 100, 50, 57, 0);
  span("TP=1 behind", l, 100, 58, 60, 2);
}

static void sizeAndMag(void)
{
  setup("G4 16 mag", G4, TMS_R1_SPRITE_16 | TMS_R1_SPRITE_MAG2);
  patt2(4, 0, 0x80);
  patt2(6, 0, 0x01);
  patt2(4, 1, 0x40);
  spr2(0, 19, 30, 5, 3);
  vpoke(COLOR2 + 1, 9);
  end2(1);

  for (unsigned y = 20; y <= 21; ++y)
  {
    const uint8_t* l = line(y);
    span("left dot", l, y, 30, 31, 3);
    span("gap", l, y, 32, 59, 0);
    span("right dot", l, y, 60, 61, 3);
    checkAt("past", y, 62, 0, l[62]);
  }
  for (unsigned y = 22; y <= 23; ++y)
  {
    const uint8_t* l = line(y);
    checkAt("row 1 off", y, 31, 0, l[31]);
    span("row 1 colour", l, y, 32, 33, 9);
    checkAt("row 1 past", y, 34, 0, l[34]);
  }
  patt2(4, 15, 0x80);
  checkAt("row 30", 50, 30, 3, line(50)[30]);
  checkAt("row 31", 51, 31, 3, line(51)[31]);
  checkAt("row 32 is past the sprite", 52, 30, 0, line(52)[30]);

  setup("G4 8 mag", G4, TMS_R1_SPRITE_MAG2);
  patt2(0, 0, 0xA0);
  spr2(0, 19, 30, 0, 3);
  end2(1);
  const uint8_t* l = line(21);
  span("dot 0", l, 21, 30, 31, 3);
  span("dot 1 clear", l, 21, 32, 33, 0);
  span("dot 2", l, 21, 34, 35, 3);
  checkAt("end", 21, 36, 0, l[36]);
}

static void scroll(void)
{
  setup("G4 R#23", G4, 0);
  patt2(0, 0, 0x80);
  patt2(0, 1, 0x80);
  spr2(0, 210, 40, 0, 4);
  end2(1);
  reg(23, 200);
  checkAt("above", 10, 40, 0, line(10)[40]);
  checkAt("row 0", 11, 40, 4, line(11)[40]);
  checkAt("row 1", 12, 40, 4, line(12)[40]);
  checkAt("row 2 empty", 13, 40, 0, line(13)[40]);

  reg(23, 0);
  spr2(0, 255, 40, 0, 4);
  checkAt("Y=255 at the top", 0, 40, 4, line(0)[40]);

  reg(8, PICO9918_V9938_R8_SPD);
  checkAt("SPD", 0, 40, 0, line(0)[40]);
  check("SPD status", 0, lineStatus);
}

static void hiRes(void)
{
  setup("G5", G5, 0);
  patt2(0, 0, 0xC0);
  spr2(0, 9, 4, 0, 14);
  spr2(1, 9, 8, 0, 1);
  end2(2);
  const uint8_t* l = line(10);
  check("x3", 0x00, l[3]);
  check("c14 x4", 0x32, l[4]);
  check("c14 x5", 0x32, l[5]);
  check("c1", 0x01, l[8]);
  check("x10", 0x00, l[10]);

  setup("G6", G6, 0);
  patt2(0, 0, 0x80);
  spr2(0, 9, 7, 0, 0x0B);
  end2(1);
  check("planar attribute", 9, tms9918->vram.bytes[((ATTR2 << 16) | (ATTR2 >> 1)) & 0x1FFFF]);
  check("planar X", 7, tms9918->vram.bytes[(((ATTR2 + 1) << 16) | ((ATTR2 + 1) >> 1)) & 0x1FFFF]);
  check("planar colour", 0x0B, tms9918->vram.bytes[(((COLOR2 + 1) << 16) | ((COLOR2 + 1) >> 1)) & 0x1FFFF]);
  l = line(10);
  check("x6", 0x00, l[6]);
  check("both nibbles", 0xBB, l[7]);
  check("x8", 0x00, l[8]);

  setup("G7", G7, TMS_R1_SPRITE_16);
  patt2(0, 0, 0x80);
  patt2(0, 1, 0x80);
  patt2(2, 0, 0x80);
  spr2(0, 9, 7, 0, 8);
  vpoke(COLOR2 + 1, 3);
  spr2(1, 9, 9, 0, 0);
  end2(2);
  l = line(10);
  check("colour 8", 0x9D, l[7]);
  check("right half", 0x9D, l[15]);
  check("colour 0 TP=0", 0x00, l[9]);
  check("colour 3", 0x0D, line(11)[7]);
  vpoke(10 * 256 + 9, 0x55);
  check("G7 colour 0 TP=0 shows the bitmap", 0x55, line(10)[9]);
  reg(8, 0x20);
  check("G7 colour 0 TP=1", 0x00, line(10)[9]);
}

static void graphics3(void)
{
  setup("G3", G3, 0);
  reg(7, 0x04);
  patt2(0, 0, 0x80);
  for (unsigned n = 0; n < 6; ++n) spr2(n, 59, (uint8_t)(20 * n), 0, (uint8_t)(9 + n));
  vpoke(COLOR2 + 16 * 2 + 0, 1);
  end2(6);
  const uint8_t* l = line(60);
  const uint8_t bg = l[255];
  check("backdrop", 4, bg & 0x0F);
  for (unsigned n = 0; n < 6; ++n) checkAt("all six", 60, 20 * n, n == 2 ? 1 : 9 + n, l[20 * n]);
  checkAt("between", 60, 1, bg, l[1]);
  check("mode 2 status", 6, lineStatus);
}

static void spriteMode1(void)
{
  setup("G1 wide tables", G1, 0);
  reg(7, 0x01);
  patt1(1, 0, 0xC0);
  spr1(0, 29, 60, 1, 6);
  spr1(1, 208, 0, 0, 0);
  const uint8_t* l = line(30);
  const uint8_t bg = l[255];
  span("drawn", l, 30, 60, 61, 6);
  checkAt("past", 30, 62, bg, l[62]);
  checkAt("above", 29, 60, bg, line(29)[60]);

  setup("G1 four", G1, 0);
  patt1(0, 0, 0x80);
  for (unsigned n = 0; n < 6; ++n) spr1(n, 49, (uint8_t)(20 * n + 10), 0, (uint8_t)(n + 2));
  spr1(6, 208, 0, 0, 0);
  l = line(50);
  for (unsigned n = 0; n < 4; ++n) checkAt("shown", 50, 20 * n + 10, n + 2, l[20 * n + 10]);
  checkAt("fifth hidden", 50, 90, l[255], l[90]);
  check("5th flag and number", PICO9918_SR0_5S | 4, lineStatus);

  setup("G2 terminator", G2, 0);
  patt1(0, 0, 0x80);
  spr1(0, 216, 0, 0, 3);
  spr1(1, 49, 30, 0, 5);
  spr1(2, 208, 0, 0, 0);
  checkAt("216 is not the end", 50, 30, 5, line(50)[30]);
  spr1(0, 208, 0, 0, 3);
  l = line(50);
  checkAt("208 is", 50, 30, l[255], l[30]);

  setup("G2 R#23", G2, 0);
  patt1(0, 0, 0x80);
  spr1(0, 100, 30, 0, 5);
  spr1(1, 0xEF, 40, 0, 6);
  spr1(2, 208, 0, 0, 0);
  reg(23, 50);
  l = line(50);
  checkAt("not yet", 50, 30, l[255], l[30]);
  checkAt("scrolled", 51, 30, 5, line(51)[30]);
  reg(23, 0xF0);
  checkAt("scrolled past the wrap", 0, 40, 6, line(0)[40]);

  reg(23, 50);
  reg(8, PICO9918_V9938_R8_SPD);
  l = line(51);
  checkAt("SPD", 51, 30, l[255], l[30]);

  setup("MC", G1, 0x08);
  patt1(1, 0, 0xC0);
  spr1(0, 29, 60, 1, 6);
  spr1(1, 208, 0, 0, 0);
  span("drawn", line(30), 30, 60, 61, 6);
}

static void collisionMode1(void)
{
  setup("G1 collision", G1, 0);
  patt1(1, 0, 0xFF);
  spr1(0, 99, 50, 1, 1);
  spr1(1, 99, 53, 1, 2);
  spr1(2, 208, 0, 0, 0);
  line(100);
  check("flag", PICO9918_SR0_COLLISION, lineStatus & PICO9918_SR0_COLLISION);
  pico9918_frame_update_interrupts(PICO9918_INST lineStatus);

  spr1(0, 109, 150, 1, 1);
  spr1(1, 109, 151, 1, 2);
  line(110);
  check("S#3 latched", 53 + 12, status(3));
  check("S#4", 0xFE, status(4));
  check("S#5 latched", 100 + 7, status(5));
  check("S#6", 0xFC, status(6));
  check("S#3 after S#5", 0, status(3));
  check("S#0", PICO9918_SR0_COLLISION, status(0) & PICO9918_SR0_COLLISION);
  line(110);
  check("S#3 second", 151 + 12, status(3));
  check("S#5 second", 110 + 7, status(5));

  setup("G2 collision leftmost", G2, 0);
  patt1(1, 0, 0xFF);
  patt1(2, 0, 0x81);
  spr1(0, 99, 200, 1, 1);
  spr1(1, 99, 203, 1, 2);
  spr1(2, 99, 60, 1, 3);
  spr1(3, 99, 60, 2, 0);
  spr1(4, 208, 0, 0, 0);
  line(100);
  check("leftmost pair, colour 0", 60 + 12, status(3));

  spr1(3, 99, 53, 2, 4);
  status(5);
  line(100);
  check("S#3 first dot", 60 + 12, status(3));

  setup("G1 collision EC", G1, 0);
  patt1(1, 0, 0xFF);
  spr1(0, 99, 0, 1, 1);
  spr1(1, 99, 30, 1, EC | 2);
  spr1(2, 208, 0, 0, 0);
  line(100);
  check("clipped left", 0 + 12, status(3));
  spr1(0, 99, 250, 1, 1);
  spr1(1, 99, 255, 1, 2);
  line(100);
  check("S#3 low", (255 + 12) & 0xFF, status(3));
  check("S#4 high", 0xFF, status(4));

  setup("G1 collision mag", G1, TMS_R1_SPRITE_16 | TMS_R1_SPRITE_MAG2);
  patt1(4, 0, 0x80);
  patt1(6, 0, 0x01);
  spr1(0, 99, 40, 4, 1);
  spr1(1, 99, 70, 4, 2);
  spr1(2, 208, 0, 0, 0);
  line(100);
  check("S#3", 70 + 12, status(3));
  check("S#5", 100 + 7, status(5));

  setup("G1 R#23 collision", G1, 0);
  patt1(1, 0, 0xFF);
  spr1(0, 99, 50, 1, 1);
  spr1(1, 99, 53, 1, 2);
  spr1(2, 208, 0, 0, 0);
  reg(23, 60);
  line(40);
  check("S#5 is the screen line", 40 + 7, status(5));
  reg(23, 0);
}

static void f18aSession(uint8_t r10, uint8_t r11)
{
  reg(PICO9918_REG_UNLOCK, PICO9918_R57_UNLOCK);
  reg(PICO9918_REG_UNLOCK, PICO9918_R57_UNLOCK);
  check("unlocked", 1, PICO9918_UNLOCKED(tms9918));
  reg(PICO9918_V9938_REG_COLOR_HI, r10);
  reg(PICO9918_V9938_REG_SPR_ATTR_HI, r11);
  reg(PICO9918_REG_UNLOCK, 0);
  check("locked", 0, PICO9918_UNLOCKED(tms9918));
}

static void f18aLeftovers(void)
{
  setup("G4 after F18A", G4, 0);
  patt2(0, 0, 0x80);
  spr2(0, 9, 40, 0, 5);
  end2(1);
  f18aSession(0xFF, 0xFF);
  checkAt("sprite table from R#11's two bits", 10, 40, 5, line(10)[40]);

  setup("G1 after F18A", G1, 0);
  patt1(0, 0, 0x80);
  spr1(0, 9, 40, 0, 5);
  spr1(1, 208, 0, 0, 0);
  f18aSession(0xFF, 0xFE);
  checkAt("sprite table from R#11's two bits", 10, 40, 5, line(10)[40]);
}

static void frameEndNumber(void)
{
  setup("G1 frame end", G1, 0);
  for (unsigned n = 0; n < 5; ++n) spr1(n, (uint8_t)(20 * n), 0, 0, 1);
  spr1(5, 208, 0, 0, 0);
  pico9918_frame_raise_end_of_frame_int(PICO9918_INST_ONLY);
  check("number", PICO9918_SR0_INT | 5, status(0));

  setup("G4 frame end", G4, 0);
  for (unsigned n = 0; n < 5; ++n) spr2(n, (uint8_t)(20 * n), 0, 0, 1);
  end2(5);
  pico9918_frame_raise_end_of_frame_int(PICO9918_INST_ONLY);
  check("number", PICO9918_SR0_INT, status(0));
}

typedef struct
{
  unsigned lines;
  unsigned first;
} seen_t;

static seen_t frameFlag(uint8_t s, uint8_t mask)
{
  static uint16_t pixels[1024];
  pico9918_frame_display_t display      = {480, false, 2, 240};
  const pico9918_frame_geometry_t geom  = pico9918_frame_geometry(PICO9918_INST &display);
  const pico9918_scanline_params_t scan = {640, display.vVirtualPixels, false, 0};
  seen_t seen                           = {0, 0};

  for (uint16_t y = 0; y < scan.vVirtualPixels; ++y)
  {
    pico9918_frame_scanline(PICO9918_INST y, &scan, pixels);
    if (y == geom.triggerScanline) pico9918_frame_end_of_scanline(PICO9918_INST_ONLY);
    if ((status(s) & mask) && seen.lines++ == 0) seen.first = y;
  }
  pico9918_frame_porch(PICO9918_INST_ONLY);
  return seen;
}

static void frameFlags(void)
{
  static const struct
  {
    const char* name;
    uint8_t r9;
    uint16_t blank;
    uint8_t border;
    uint8_t scale;
  } modes[] = {{"192 lines", 0x00, 48, 24, 1},
               {"212 lines", 0x80, 28, 14, 1},
               {"384 lines", 0x0C, 96, 48, 2},
               {"424 lines", 0x8C, 56, 28, 2}};
  static const uint8_t rows[] = {1, 20, 127, 128, 150, 190};

  for (unsigned m = 0; m < sizeof(modes) / sizeof(modes[0]); ++m)
  {
    setup(modes[m].name, G6 | TMS_R0_INT_SCANLINE, 0);
    reg(9, modes[m].r9);
    frameFlag(2, 0);
    check("VR lines", modes[m].blank, frameFlag(2, 0x40).lines);

    for (unsigned r = 0; r < sizeof(rows); ++r)
    {
      reg(19, rows[r]);
      frameFlag(1, 0);
      const seen_t fh = frameFlag(1, PICO9918_SR1_HF);
      check("FH once a frame", 1, fh.lines);
      check("FH line", modes[m].border + rows[r] * modes[m].scale, fh.first);
    }
  }
  reg(9, 0);
  reg(19, 0);
}

static void verticalAdjust(void)
{
  static const struct
  {
    const char* name;
    uint8_t r9;
    uint16_t displayPixels;
    bool interlaced;
    uint16_t virtualPixels;
    int border;
    int scale;
  } modes[] = {{"192 lines", 0x00, 480, false, 240, 24, 1}, {"212 lines", 0x80, 480, false, 240, 14, 1},
               {"384 lines", 0x0C, 480, false, 240, 48, 2}, {"424 lines", 0x8C, 480, false, 240, 28, 2},
               {"PAL 212", 0x80, 268, true, 268, 28, 1},    {"NTSC 192", 0x00, 220, true, 220, 14, 1},
               {"NTSC 212", 0x80, 220, true, 220, 4, 1},    {"NTSC 424", 0x8C, 220, true, 220, 4, 1}};

  for (unsigned m = 0; m < sizeof(modes) / sizeof(modes[0]); ++m)
  {
    setup(modes[m].name, G4, 0);
    reg(9, modes[m].r9);
    for (int v = -7; v <= 8; ++v)
    {
      reg(18, (uint8_t)(((v < 0 ? -v : 16 - v) & 15) << 4));
      pico9918_frame_display_t display = {modes[m].displayPixels, modes[m].interlaced, 1, modes[m].virtualPixels};
      const pico9918_frame_geometry_t geom = pico9918_frame_geometry(PICO9918_INST &display);

      int want = modes[m].border + v * modes[m].scale;
      if (want < 0) want = 0;
      if (want > 2 * modes[m].border) want = 2 * modes[m].border;
      check("top border", want, geom.vBorder);
      check("trigger", want + geom.vPixels, geom.triggerScanline);
    }
  }

  setup("R#18 frame", G4 | TMS_R0_INT_SCANLINE, 0);
  reg(9, 0x80);
  reg(19, 20);
  for (int v = -7; v <= 8; v += 15)
  {
    reg(18, v < 0 ? 0x70 : 0x80);
    frameFlag(2, 0);
    check("VR lines", 28, frameFlag(2, 0x40).lines);
    frameFlag(1, 0);
    const seen_t fh = frameFlag(1, PICO9918_SR1_HF);
    check("FH once a frame", 1, fh.lines);
    check("FH line", 14 + v + 20, fh.first);
  }
  reg(9, 0);
  reg(18, 0);
  reg(19, 0);
}

static void blankedBitmap(void)
{
  static const struct
  {
    const char* name;
    uint8_t r0;
    uint8_t fill;
  } modes[] = {{"G5 blanked", G5, 0x12}, {"G6 blanked", G6, 0x66}, {"G7 blanked", G7, 0x96}};

  for (unsigned m = 0; m < sizeof(modes) / sizeof(modes[0]); ++m)
  {
    setup(modes[m].name, modes[m].r0, 0);
    memset(tms9918->vram.bytes, 0xA5, PICO9918_VRAM_BYTES);
    reg(7, 0x96);
    reg(1, 0x00);
    const uint8_t* px = line(20);
    for (unsigned x = 0; x < 256; ++x)
    {
      if (px[x] == modes[m].fill) continue;
      checkAt("fill", 20, x, modes[m].fill, px[x]);
      break;
    }
  }
}

static int setBase(uint8_t base)
{
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE] = base;
  pico9918_config_apply_now(PICO9918_INST true);
  if (tms9918->vdpBase == base) return 1;
  printf("FAIL: base %u did not apply\n", base);
  return 0;
}

#if PICO9918_V9958_BASE
/* source pixel p of the G4 test line is colour (p / 2) % 15 + 1 */
static unsigned g4Colour(unsigned p)
{
  return (p / 2) % 15 + 1;
}

static void g4Line(uint32_t page)
{
  for (unsigned i = 0; i < 128; ++i) vpoke(page + 10 * 128 + i, (uint8_t)(g4Colour(2 * i) * 0x11));
}

static void hScrollBitmap(void)
{
  setup("V9958 G4 R#26", G4, 0);
  end2(0);
  g4Line(0);
  reg(26, 1);
  const uint8_t* l = line(10);
  checkAt("rotated", 10, 0, g4Colour(8), l[0]);
  checkAt("last of the page", 10, 247, g4Colour(255), l[247]);
  checkAt("wrapped", 10, 248, g4Colour(0), l[248]);
  checkAt("end", 10, 255, g4Colour(7), l[255]);
  reg(26, 0x21);
  checkAt("H08 ignored without SP2", 10, 0, g4Colour(8), line(10)[0]);

  setup("V9958 G4 SP2", G4, 0);
  end2(0);
  reg(2, 0x3F);
  for (unsigned i = 0; i < 128; ++i)
  {
    vpoke(10 * 128 + i, 0x11);
    vpoke(0x8000 + 10 * 128 + i, 0x22);
  }
  checkAt("R#2's page", 10, 0, 2, line(10)[0]);
  reg(25, PICO9918_V9958_R25_SP2);
  checkAt("even page first", 10, 0, 1, line(10)[0]);
  reg(26, 1);
  l = line(10);
  checkAt("even page", 10, 0, 1, l[0]);
  checkAt("then odd", 10, 248, 2, l[248]);
  reg(26, 0x21);
  l = line(10);
  checkAt("odd page", 10, 0, 2, l[0]);
  checkAt("then even", 10, 248, 1, l[248]);
  reg(2, 0x1F);
  l = line(10);
  checkAt("SP2 wants A15", 10, 0, 1, l[0]);
  checkAt("SP2 wants A15 right", 10, 248, 1, l[248]);

  setup("V9958 G4 R#27", G4, 0);
  end2(0);
  g4Line(0);
  reg(7, 5);
  reg(27, 3);
  l = line(10);
  span("border", l, 10, 0, 2, 5);
  checkAt("shifted", 10, 3, g4Colour(0), l[3]);
  checkAt("shifted odd", 10, 5, g4Colour(2), l[5]);
  checkAt("right edge", 10, 255, g4Colour(252), l[255]);
  reg(27, 4);
  l = line(10);
  span("whole word", l, 10, 0, 3, 5);
  checkAt("whole word shifted", 10, 4, g4Colour(0), l[4]);
  reg(27, 7);
  l = line(10);
  span("seven", l, 10, 0, 6, 5);
  checkAt("seven shifted", 10, 7, g4Colour(0), l[7]);
  checkAt("seven right edge", 10, 255, g4Colour(248), l[255]);

  patt2(0, 0, 0x80);
  spr2(0, 9, 0, 0, 9);
  end2(1);
  checkAt("sprites do not shift", 10, 0, 9, line(10)[0]);
  reg(25, PICO9918_V9958_R25_MSK);
  l = line(10);
  span("MSK covers sprites", l, 10, 0, 7, 5);
  checkAt("MSK ends", 10, 8, g4Colour(1), l[8]);

  setup("V9958 G5", G5, 0);
  end2(0);
  reg(7, 0x09);
  vpoke(10 * 128 + 4, 0xE4);
  reg(26, 1);
  reg(27, 1);
  l = line(10);
  checkAt("border pair", 10, 0, 0x21, l[0]);
  checkAt("16 dots a step, 2 a dot", 10, 1, 0x32, l[1]);
  checkAt("second pair", 10, 2, 0x11, l[2]);

  setup("V9958 G7", G7, 0);
  end2(0);
  reg(7, 0x6A);
  for (unsigned i = 0; i < 128; ++i)
  {
    vpoke(10 * 256 + 2 * i, (uint8_t)i);
    vpoke(10 * 256 + 2 * i + 1, (uint8_t)(0x80 | i));
  }
  reg(26, 1);
  reg(27, 2);
  l = line(10);
  span("GRB border", l, 10, 0, 1, 0x6A);
  checkAt("planar rotated", 10, 2, 4, l[2]);
  checkAt("planar rotated odd", 10, 3, 0x84, l[3]);
  checkAt("planar wrapped", 10, 250, 0, l[250]);
}

static void hScrollTiles(void)
{
  setup("V9958 G1 R#26", G1, 0);
  spr1(0, 208, 0, 0, 0);
  reg(3, 0x80);
  reg(4, 0x01);
  for (unsigned k = 0; k < 32; ++k)
  {
    vpoke(0x7C00 + k, (uint8_t)(8 * k));
    vpoke(0x800 + 64 * k, 0xFF);
    vpoke(0x2000 + k, (uint8_t)(((k % 14 + 2) << 4) | 1));
  }
  reg(26, 1);
  const uint8_t* l = line(0);
  span("tile 1 first", l, 0, 0, 7, 3);
  checkAt("tile 31", 0, 240, (31 % 14) + 2, l[240]);
  span("tile 0 wraps", l, 0, 248, 255, 2);

  reg(26, 0);
  reg(7, 0x05);
  reg(27, 2);
  l = line(0);
  span("border", l, 0, 0, 1, 5);
  span("tile 0 shifted", l, 0, 2, 9, 2);
  checkAt("tile 1", 0, 10, 3, l[10]);

  setup("V9958 G1 SP2", G1, 0);
  spr1(0, 208, 0, 0, 0);
  reg(2, 0x3F);
  reg(3, 0x80);
  reg(4, 0x01);
  vpoke(0x800 + 64 * 1, 0xFF);
  vpoke(0x800 + 64 * 2, 0xFF);
  vpoke(0x2000, 0x31);
  for (unsigned k = 0; k < 32; ++k)
  {
    vpoke(0x7C00 + k, 8);
    vpoke(0xFC00 + k, 16);
  }
  vpoke(0x2001, 0x41);
  vpoke(0x2002, 0x51);
  checkAt("R#2's table", 0, 0, 5, line(0)[0]);
  reg(25, PICO9918_V9958_R25_SP2);
  reg(26, 1);
  l = line(0);
  checkAt("A15 clear first", 0, 0, 4, l[0]);
  checkAt("then A15 set", 0, 248, 5, l[248]);
  reg(26, 0x21);
  l = line(0);
  checkAt("A15 set first", 0, 0, 5, l[0]);
  checkAt("then A15 clear", 0, 248, 4, l[248]);
}

static void hScrollText(void)
{
  setup("V9958 TEXT1", 0, 0x10);
  reg(4, 0x01);
  reg(7, 0xF4);
  vpoke(0x800 + 8, 0xFC);
  for (unsigned k = 0; k < 40; ++k) vpoke(0x7C00 + k, 1);
  reg(26, 5);
  reg(27, 3);
  const uint8_t* l = line(0);
  span("left", l, 0, 0, 10, 4);
  span("text, R#26 ignored", l, 0, 11, 247, 15);
  span("right border holds", l, 0, 248, 255, 4);
}

static int clamp5(int v, int d)
{
  v = (v < 0 ? 0 : v > 31 ? 31 : v) + d;
  return (v > 31 ? 31 : v) >> 1;
}

/* the colour at an even line's dot x, where the lost fifth bit dithers in on odd dots */
static uint32_t yjkDot(unsigned x, int y, int j, int k)
{
  const int d = x & 1;
  const int r = clamp5(y + j, d), g = clamp5(y + k, d), b = clamp5((5 * y - 2 * j - k + 2) >> 2, d);
  return PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12((uint16_t)(r | (g << 12) | (b << 8))));
}

/* four dots from Y and a signed 6-bit J and K, as the databook lays them out */
static void yjkGroup(unsigned x, const int y[4], int j, int k, unsigned aMask)
{
  const unsigned low[4] = {(unsigned)k & 7, ((unsigned)k >> 3) & 7, (unsigned)j & 7, ((unsigned)j >> 3) & 7};
  for (unsigned q = 0; q < 4; ++q)
  {
    const unsigned dot = x + q;
    const uint8_t b    = (uint8_t)((y[q] << 3) | low[q] | ((aMask >> q) & 1 ? 8 : 0));
    vpoke(10 * 256 + dot, b);
  }
}

static void yjk(void)
{
  uint32_t out[TMS9918_PIXELS_X];
  static const int ys[4]  = {4, 12, 20, 28};
  static const int yae[4] = {16, 5 << 1, 20, 9 << 1};

  setup("V9958 YJK", G7, 0);
  end2(0);
  yjkGroup(0, ys, -3, 5, 0);
  yjkGroup(4, ys, 31, -32, 0);
  reg(25, PICO9918_V9958_R25_YJK);
  pico9918_palette_regenerate(PICO9918_INST false);
  const uint8_t* l = line(10);
  pico9918_v9958_yjk_expand(out, l);
  for (unsigned q = 0; q < 4; ++q)
  {
    checkAt("YJK", 10, q, 1, out[q] == yjkDot(q, ys[q], -3, 5));
    checkAt("YJK clamped", 10, 4 + q, 1, out[4 + q] == yjkDot(4 + q, ys[q], 31, -32));
  }

  reg(16, 5);
  pico9918_write_port(PICO9918_INST 2, 0x70);
  pico9918_write_port(PICO9918_INST 2, 0x00);
  reg(16, 9);
  pico9918_write_port(PICO9918_INST 2, 0x07);
  pico9918_write_port(PICO9918_INST 2, 0x07);
  yjkGroup(0, yae, 2, -1, 0x0A);
  reg(25, PICO9918_V9958_R25_YJK | PICO9918_V9958_R25_YAE);
  pico9918_palette_regenerate(PICO9918_INST false);
  l = line(10);
  pico9918_v9958_yjk_expand(out, l);
  checkAt("YAE colour dot", 10, 0, 1, out[0] == yjkDot(0, 16, 2, -1));
  checkAt("YAE palette dot", 10, 1, 5, l[1]);
  checkAt("YAE palette colour", 10, 1, 1, out[1] == pico9918_palette_lut[5]);
  checkAt("YAE colour dot, A clear", 10, 2, 1, out[2] == yjkDot(2, 20, 2, -1));
  checkAt("YAE second palette dot", 10, 3, 9, l[3]);

  patt2(0, 0, 0x80);
  spr2(0, 9, 4, 0, 9);
  end2(1);
  l = line(10);
  checkAt("sprite takes the palette", 10, 4, 9, l[4]);
  pico9918_v9958_yjk_expand(out, l);
  checkAt("sprite colour", 10, 4, 1, out[4] == pico9918_palette_lut[9]);

  end2(0);
  reg(25, PICO9918_V9958_R25_YJK);
  reg(7, 0x6A);
  reg(27, 2);
  l = line(10);
  pico9918_v9958_yjk_expand(out, l);
  checkAt("shifted border", 10, 0, 1, out[0] == pico9918_v9938_border(PICO9918_INST_ONLY));
  checkAt("group shifted whole", 10, 2, 1, out[2] == yjkDot(0, 16, 2, -1));
}
#endif

int main(void)
{
  pico9918_init();
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_MDE1_MODE] = PICO9918_MDE1_ACTIVE_HIGH;
  if (!setBase(PICO9918_BASE_V9938)) return 1;

  perLineColour();
  ninthSprite();
  earlyClock();
  orColour();
  collision();
  sizeAndMag();
  scroll();
  hiRes();
  graphics3();
  spriteMode1();
  collisionMode1();
  frameEndNumber();
  frameFlags();
  verticalAdjust();
  f18aLeftovers();
  blankedBitmap();

#if PICO9918_V9958_BASE
  if (!setBase(PICO9918_BASE_V9958)) return 1;
  hScrollBitmap();
  hScrollTiles();
  hScrollText();
  yjk();
#endif

  if (failures)
  {
    printf("v9938spr: %d failure(s)\n", failures);
    return 1;
  }
  printf("v9938spr: all passed\n");
  return 0;
}
