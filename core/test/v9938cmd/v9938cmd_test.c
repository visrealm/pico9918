/**
 * \file
 * \brief pico9918-core - the V9938 command engine
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Every command driven through the host ports as an MSX would drive it, then checked
 * against VRAM. Expected values come from the V9938 Technical Data Book's page layout
 * and command descriptions, and from openMSX where the book is silent.
 */

#include "impl/pico9918_priv.h"
#include "pico9918_config.h"
#include "gpu/gpu.h"

#include <stdio.h>
#include <string.h>

#define MAJ 0x01
#define EQ  0x02
#define DIX 0x04
#define DIY 0x08
#define MXS 0x10
#define MXD 0x20

#define HMMC 0xF0
#define YMMM 0xE0
#define HMMM 0xD0
#define HMMV 0xC0
#define LMMC 0xB0
#define LMCM 0xA0
#define LMMM 0x90
#define LMMV 0x80
#define LINE 0x70
#define SRCH 0x60
#define PSET 0x50
#define POINT 0x40

#define IMP  0x0
#define AND  0x1
#define OR   0x2
#define EOR  0x3
#define NOT  0x4
#define TIMP 0x8
#define TAND 0x9
#define TOR  0xA
#define TEOR 0xB
#define TNOT 0xC

#define TR 0x80
#define BD 0x10
#define CE 0x01

static int failures;
static const char* scope = "";

static void check(const char* what, unsigned want, unsigned got)
{
  if (want == got) return;
  ++failures;
  printf("  FAIL %s %s: want %02x got %02x\n", scope, what, want, got);
}

#define V(A) (tms9918->vram.bytes[A])

static void reg(uint8_t r, uint8_t v)
{
  pico9918_write_port(PICO9918_INST 1, v);
  pico9918_write_port(PICO9918_INST 1, (uint8_t)(0x80 | r));
}

static bool step(uint32_t budget)
{
  tms9918->v9938.cmd.produced = tms9918->v9938.cmd.spent + PICO9918_V9938_FRAME_TICKS;
  return pico9918_cmd_step(PICO9918_INST budget);
}

static uint8_t status(uint8_t s)
{
  reg(15, s);
  const uint8_t v = pico9918_read_port(PICO9918_INST 1);
  reg(15, 0);
  return v;
}

static uint8_t s2(void)
{
  return status(2) & (TR | BD | CE);
}

static void setup(unsigned sx, unsigned sy, unsigned dx, unsigned dy, unsigned nx, unsigned ny, uint8_t clr,
                  uint8_t arg, uint8_t cmd)
{
  const uint8_t b[15] = {(uint8_t)sx, (uint8_t)(sx >> 8), (uint8_t)sy, (uint8_t)(sy >> 8), (uint8_t)dx,
                         (uint8_t)(dx >> 8), (uint8_t)dy, (uint8_t)(dy >> 8), (uint8_t)nx, (uint8_t)(nx >> 8),
                         (uint8_t)ny, (uint8_t)(ny >> 8), clr, arg, cmd};

  reg(17, 32);
  for (unsigned i = 0; i < sizeof(b); ++i) pico9918_write_port(PICO9918_INST 3, b[i]);
}

static void run(void)
{
  unsigned guard = 0;
  while (step(7))
  {
    if (++guard > 1000000)
    {
      check("runaway", 0, 1);
      return;
    }
  }
  check("CE after run", 0, s2() & CE);
}

static void cmd(unsigned sx, unsigned sy, unsigned dx, unsigned dy, unsigned nx, unsigned ny, uint8_t clr,
                uint8_t arg, uint8_t c)
{
  setup(sx, sy, dx, dy, nx, ny, clr, arg, c);
  run();
}

static unsigned regPair(uint8_t r)
{
  return TMS_REGISTER(tms9918, r) | (TMS_REGISTER(tms9918, r + 1) << 8);
}

typedef struct
{
  const char* name;
  uint8_t r0;
  uint8_t bpp;
  uint16_t width;
  bool planar;
} vmode_t;

static const vmode_t MODES[4] = {
  {"G4", 0x06, 4, 256, false},
  {"G5", 0x08, 2, 512, false},
  {"G6", 0x0A, 4, 512, true},
  {"G7", 0x0E, 8, 256, true},
};

static void setMode(const vmode_t* m)
{
  reg(0, m->r0);
  reg(1, 0x40);
}

static void clearVram(void)
{
  memset(tms9918->vram.bytes, 0, PICO9918_VRAM_BYTES);
}

static uint32_t physOf(const vmode_t* m, unsigned x, unsigned y)
{
  const uint32_t lin = y * (m->width * m->bpp / 8u) + x * m->bpp / 8u;
  return m->planar ? (((lin & 1) << 16) | (lin >> 1)) : lin;
}

static unsigned shiftOf(const vmode_t* m, unsigned x)
{
  const unsigned ppb = 8u / m->bpp;
  return (ppb - 1 - x % ppb) * m->bpp;
}

static uint8_t pixGet(const vmode_t* m, unsigned x, unsigned y)
{
  return (uint8_t)((V(physOf(m, x, y)) >> shiftOf(m, x)) & ((1u << m->bpp) - 1));
}

static void pixSet(const vmode_t* m, unsigned x, unsigned y, uint8_t c)
{
  const uint8_t mask = (uint8_t)(((1u << m->bpp) - 1) << shiftOf(m, x));
  const uint32_t a   = physOf(m, x, y);
  V(a)               = (uint8_t)((V(a) & ~mask) | ((c << shiftOf(m, x)) & mask));
}

static uint8_t byteToPix(const vmode_t* m, uint8_t b, unsigned x)
{
  return (uint8_t)((b >> shiftOf(m, x)) & ((1u << m->bpp) - 1));
}

static void everyMode(const vmode_t* m)
{
  const unsigned ppb = 8u / m->bpp;
  const uint8_t cm   = (uint8_t)((1u << m->bpp) - 1);
  char what[64];

  scope = m->name;
  clearVram();
  setMode(m);

  cmd(0, 0, 2 * ppb, 7, 3 * ppb, 2, 0xA5, 0, HMMV);
  for (unsigned y = 7; y <= 9; ++y)
    for (unsigned x = 2 * ppb - 1; x <= 5 * ppb; ++x)
    {
      const bool in = y < 9 && x >= 2 * ppb && x < 5 * ppb;
      snprintf(what, sizeof(what), "HMMV %u,%u", x, y);
      check(what, in ? byteToPix(m, 0xA5, x) : 0, pixGet(m, x, y));
    }
  check("HMMV DY", 9, regPair(38));
  check("HMMV NY", 0, regPair(42));
  check("HMMV CMR", 0, TMS_REGISTER(tms9918, 46));

  cmd(0, 0, 3, 20, 5, 3, 0x5B, 0, LMMV);
  for (unsigned y = 20; y <= 23; ++y)
    for (unsigned x = 2; x <= 8; ++x)
    {
      snprintf(what, sizeof(what), "LMMV %u,%u", x, y);
      check(what, (y < 23 && x >= 3 && x <= 7) ? (0x5B & cm) : 0, pixGet(m, x, y));
    }

  for (unsigned y = 50; y < 52; ++y)
    for (unsigned x = 0; x < m->width; ++x) pixSet(m, x, y, (uint8_t)((x * 7 + y) & cm));

  cmd(1, 50, 17, 60, 6, 2, 0, 0, LMMM | IMP);
  for (unsigned y = 60; y < 63; ++y)
    for (unsigned x = 16; x < 24; ++x)
    {
      const bool in = y < 62 && x >= 17 && x < 23;
      snprintf(what, sizeof(what), "LMMM %u,%u", x, y);
      check(what, in ? pixGet(m, x - 16, y - 10) : 0, pixGet(m, x, y));
    }
  check("LMMM SY", 52, regPair(34));
  check("LMMM DY", 62, regPair(38));

  cmd(ppb, 50, 10 * ppb, 70, 3 * ppb, 2, 0, 0, HMMM);
  for (unsigned y = 70; y < 73; ++y)
    for (unsigned x = 10 * ppb - 1; x <= 13 * ppb; ++x)
    {
      const bool in = y < 72 && x >= 10 * ppb && x < 13 * ppb;
      snprintf(what, sizeof(what), "HMMM %u,%u", x, y);
      check(what, in ? pixGet(m, x - 9 * ppb, y - 20) : 0, pixGet(m, x, y));
    }

  cmd(0, 50, 2 * ppb, 80, 1, 2, 0, 0, YMMM);
  for (unsigned y = 80; y < 83; ++y)
    for (unsigned x = 0; x < m->width; ++x)
    {
      const bool in = y < 82 && x >= 2 * ppb;
      snprintf(what, sizeof(what), "YMMM %u,%u", x, y);
      check(what, in ? pixGet(m, x, y - 30) : 0, pixGet(m, x, y));
    }
  check("YMMM SY", 52, regPair(34));
  check("YMMM DY", 82, regPair(38));

  setup(0, 0, 0, 90, 2 * ppb, 2, 0x11, 0, HMMC);
  check("HMMC start", TR | CE, s2());
  reg(44, 0x22);
  reg(44, 0x33);
  check("HMMC mid", TR | CE, s2());
  reg(44, 0x44);
  check("HMMC end", 0, s2() & CE);
  {
    const uint8_t data[4] = {0x11, 0x22, 0x33, 0x44};
    for (unsigned y = 90; y < 92; ++y)
      for (unsigned x = 0; x < 2 * ppb; ++x)
      {
        snprintf(what, sizeof(what), "HMMC %u,%u", x, y);
        check(what, byteToPix(m, data[(y - 90) * 2 + x / ppb], x), pixGet(m, x, y));
      }
  }
  check("HMMC DY", 92, regPair(38));

  setup(0, 0, 5, 95, 2, 2, 1, 0, LMMC);
  check("LMMC start", TR | CE, s2());
  reg(44, 2);
  reg(44, 3);
  reg(44, 4);
  check("LMMC end", 0, s2() & CE);
  check("LMMC 5,95", 1 & cm, pixGet(m, 5, 95));
  check("LMMC 6,95", 2 & cm, pixGet(m, 6, 95));
  check("LMMC 5,96", 3 & cm, pixGet(m, 5, 96));
  check("LMMC 6,96", 4 & cm, pixGet(m, 6, 96));
  check("LMMC 7,95", 0, pixGet(m, 7, 95));

  setup(5, 95, 0, 0, 2, 2, 0, 0, LMCM);
  for (unsigned i = 1; i <= 4; ++i)
  {
    snprintf(what, sizeof(what), "LMCM S#2 %u", i);
    check(what, TR | (i < 4 ? CE : 0), s2());
    snprintf(what, sizeof(what), "LMCM S#7 %u", i);
    check(what, i & cm, status(7));
  }
  check("LMCM TR after", 0, s2());
  check("LMCM SY", 97, regPair(34));

  cmd(0, 0, 10, 100, 7, 0, 0xFF, 0, LINE);
  for (unsigned x = 9; x <= 18; ++x)
  {
    snprintf(what, sizeof(what), "LINE %u", x);
    check(what, (x >= 10 && x <= 17) ? cm : 0, pixGet(m, x, 100));
  }
  check("LINE DY", 100, regPair(38));

  cmd(0, 0, m->width - 1u, 101, 0, 0, 0x03, 0, PSET);
  check("PSET", 3, pixGet(m, m->width - 1u, 101));
  cmd(m->width - 1u, 101, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT", 3, status(7));

  cmd(0, 101, 0, 0, 0, 0, 3, EQ, SRCH);
  check("SRCH BD", BD, s2());
  check("SRCH S#8", (m->width - 1u) & 0xFF, status(8));
  check("SRCH S#9", ((m->width - 1u) >> 8) | 0xFE, status(9));
  check("SRCH BD read", 0, s2());
}

static void logicalOps(void)
{
  static const struct
  {
    uint8_t op, clr, want;
  } cases[] = {
    {IMP, 3, 0x3A},  {AND, 3, 0x1A},  {OR, 3, 0x7A},   {EOR, 3, 0x6A},   {NOT, 3, 0xCA},
    {IMP, 0xF3, 0x3A}, {AND, 0, 0x0A}, {NOT, 0, 0xFA},  {TIMP, 0, 0x5A},  {TAND, 0, 0x5A},
    {TOR, 0, 0x5A},  {TEOR, 0, 0x5A}, {TNOT, 0, 0x5A}, {TIMP, 3, 0x3A},  {TAND, 3, 0x1A},
    {TOR, 3, 0x7A},  {TEOR, 3, 0x6A}, {TNOT, 3, 0xCA}, {0x5, 3, 0x5A},   {0xF, 3, 0x5A},
  };
  char what[32];

  scope = "logop";
  clearVram();
  setMode(&MODES[0]);
  for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
  {
    V(0) = 0x5A;
    cmd(0, 0, 0, 0, 1, 1, cases[i].clr, 0, (uint8_t)(LMMV | cases[i].op));
    snprintf(what, sizeof(what), "LMMV #%u", i);
    check(what, cases[i].want, V(0));

    V(0) = 0x5A;
    cmd(0, 0, 0, 0, 0, 0, cases[i].clr, 0, (uint8_t)(PSET | cases[i].op));
    snprintf(what, sizeof(what), "PSET #%u", i);
    check(what, cases[i].want, V(0));

    V(0) = 0xA5;
    setup(0, 0, 1, 0, 1, 1, cases[i].clr, 0, (uint8_t)(LMMC | cases[i].op));
    snprintf(what, sizeof(what), "LMMC odd #%u", i);
    check(what, (uint8_t)((cases[i].want << 4) | (cases[i].want >> 4)), V(0));
    check("LMMC done", 0, s2() & CE);
  }

  V(0)   = 0x5A;
  V(128) = 0x03;
  cmd(1, 1, 0, 0, 1, 1, 0, 0, LMMM | EOR);
  check("LMMM EOR", 0x6A, V(0));
  V(128) = 0x00;
  cmd(1, 1, 0, 0, 1, 1, 0, 0, LMMM | TIMP);
  check("LMMM TIMP 0", 0x6A, V(0));
  cmd(1, 1, 0, 0, 1, 1, 0, 0, LMMM | IMP);
  check("LMMM IMP 0", 0x0A, V(0));

  setMode(&MODES[3]);
  V(0) = 0xF0;
  cmd(0, 0, 0, 0, 0, 0, 0x3C, 0, PSET | EOR);
  check("G7 PSET EOR", 0xCC, V(0));
  V(0x10000) = 0x0F;
  cmd(0, 0, 1, 0, 0, 0, 0x80, 0, PSET | OR);
  check("G7 PSET OR odd", 0x8F, V(0x10000));
}

static void g4Specifics(void)
{
  scope = "G4";
  clearVram();
  setMode(&MODES[0]);

  cmd(0, 0, 11, 5, 6, 2, 0xAB, 0, HMMV);
  check("HMMV odd DX left", 0, V(5 * 128 + 4));
  check("HMMV odd DX 5", 0xAB, V(5 * 128 + 5));
  check("HMMV odd DX 7", 0xAB, V(5 * 128 + 7));
  check("HMMV odd DX right", 0, V(5 * 128 + 8));
  check("HMMV line 6", 0xAB, V(6 * 128 + 7));

  cmd(0, 0, 20, 10, 4, 3, 0x77, DIX | DIY, HMMV);
  for (unsigned y = 7; y <= 11; ++y)
    for (unsigned b = 8; b <= 11; ++b)
      check("HMMV DIX DIY", (y >= 8 && y <= 10 && (b == 9 || b == 10)) ? 0x77 : 0, V(y * 128 + b));
  check("HMMV DIY DY", 7, regPair(38));

  cmd(0, 0, 0, 200, 0, 1, 0x12, 0, HMMV);
  check("HMMV NX=0 first", 0x12, V(200 * 128));
  check("HMMV NX=0 last", 0x12, V(200 * 128 + 127));
  check("HMMV NX=0 next line", 0, V(201 * 128));

  cmd(0, 0, 250, 202, 20, 1, 0x34, 0, HMMV);
  check("HMMV clip 124", 0, V(202 * 128 + 124));
  check("HMMV clip 125", 0x34, V(202 * 128 + 125));
  check("HMMV clip 127", 0x34, V(202 * 128 + 127));
  check("HMMV clip no wrap", 0, V(203 * 128));

  cmd(0, 0, 0, 0, 2, 0, 0x56, 0, HMMV);
  check("HMMV NY=0 line 0", 0x56, V(0));
  check("HMMV NY=0 line 1023", 0x56, V(1023 * 128));
  check("HMMV NY=0 col 1", 0, V(1023 * 128 + 1));
  check("HMMV NY=0 DY", 0, regPair(38));
  check("HMMV NY=0 NY", 0, regPair(42));

  clearVram();
  cmd(0, 0, 4, 3, 2, 0, 0x9C, DIY, HMMV);
  check("HMMV NY=0 DIY line 0", 0x9C, V(2));
  check("HMMV NY=0 DIY line 3", 0x9C, V(3 * 128 + 2));
  check("HMMV NY=0 DIY 1023", 0, V(1023 * 128 + 2));
  check("HMMV NY=0 DIY NY", 1020, regPair(42));

  clearVram();
  V(0) = 0x12;
  V(1) = 0x34;
  cmd(1, 0, 4, 2, 3, 1, 0, 0, LMMM);
  check("LMMM 2", 0x23, V(2 * 128 + 2));
  check("LMMM 3", 0x40, V(2 * 128 + 3));
  check("LMMM SY", 1, regPair(34));
  check("LMMM DY", 3, regPair(38));
  cmd(3, 0, 10, 2, 3, 1, 0, DIX, LMMM);
  check("LMMM DIX 4", 0x23, V(2 * 128 + 4));
  check("LMMM DIX 5", 0x40, V(2 * 128 + 5));

  clearVram();
  for (unsigned b = 0; b < 128; ++b) V(b) = (uint8_t)(b + 1);
  cmd(0, 0, 4, 10, 99, 1, 0, 0, YMMM);
  check("YMMM 1", 0, V(10 * 128 + 1));
  check("YMMM 2", 3, V(10 * 128 + 2));
  check("YMMM 127", 128, V(10 * 128 + 127));
  check("YMMM SY", 1, regPair(34));
  check("YMMM DY", 11, regPair(38));
  cmd(0, 0, 4, 12, 0, 1, 0, DIX, YMMM);
  check("YMMM DIX 0", 1, V(12 * 128));
  check("YMMM DIX 2", 3, V(12 * 128 + 2));
  check("YMMM DIX 3", 0, V(12 * 128 + 3));

  clearVram();
  V(0)   = 0x12;
  V(1)   = 0x34;
  V(128) = 0x56;
  V(129) = 0x78;
  setup(0, 0, 0, 0, 3, 2, 0, 0, LMCM);
  {
    static const uint8_t want[6] = {1, 2, 3, 5, 6, 7};
    for (unsigned i = 0; i < 6; ++i)
    {
      check("LMCM S#2", TR | (i < 5 ? CE : 0), s2());
      check("LMCM S#7", want[i], status(7));
    }
  }
  check("LMCM TR cleared", 0, s2());
  check("LMCM SY", 2, regPair(34));
  check("LMCM NY", 0, regPair(42));
  check("LMCM CMR", 0, TMS_REGISTER(tms9918, 46));

  clearVram();
  setup(0, 0, 1, 0, 3, 1, 7, 0, LMMC);
  check("LMMC first", 0x07, V(0));
  reg(44, 8);
  reg(44, 9);
  check("LMMC 0", 0x07, V(0));
  check("LMMC 1", 0x89, V(1));
  check("LMMC done", 0, s2() & CE);

  clearVram();
  cmd(0, 0, 0, 0, 4, 2, 0x0F, 0, LINE);
  check("LINE x 0", 0xF0, V(0));
  check("LINE x 1", 0x0F, V(128));
  check("LINE x 2", 0xF0, V(129));
  check("LINE x 3", 0x0F, V(256 + 1));
  check("LINE x 4", 0xF0, V(256 + 2));
  check("LINE x row0", 0, V(1));
  check("LINE x row2", 0, V(256));
  check("LINE x DY", 2, regPair(38));

  clearVram();
  cmd(0, 0, 10, 20, 3, 1, 0x0F, MAJ | DIX | DIY, LINE);
  check("LINE y 20", 0xF0, V(20 * 128 + 5));
  check("LINE y 19", 0xF0, V(19 * 128 + 5));
  check("LINE y 18", 0x0F, V(18 * 128 + 4));
  check("LINE y 17", 0x0F, V(17 * 128 + 4));
  check("LINE y 16", 0, V(16 * 128 + 4) | V(16 * 128 + 5));
  check("LINE y DY", 16, regPair(38));

  clearVram();
  cmd(0, 0, 254, 0, 10, 0, 0x01, 0, LINE);
  check("LINE edge", 0x11, V(127));
  check("LINE edge no wrap", 0, V(0));

  clearVram();
  cmd(0, 0, 4, 1, 5, 0, 0x01, MAJ | DIY, LINE);
  check("LINE top 1", 0x10, V(128 + 2));
  check("LINE top 0", 0x10, V(2));
  check("LINE top 1023", 0, V(1023 * 128 + 2));

  clearVram();
  V(3 * 128 + 3) = 0x05;
  cmd(2, 3, 0, 0, 0, 0, 5, EQ, SRCH);
  check("SRCH eq BD", BD, s2());
  check("SRCH eq S#8", 7, status(8));
  check("SRCH eq S#9", 0xFE, status(9));
  check("SRCH BD cleared", 0, s2());

  cmd(2, 3, 0, 0, 0, 0, 0, 0, SRCH);
  check("SRCH ne BD", BD, s2());
  check("SRCH ne S#8", 7, status(8));
  status(9);

  cmd(2, 3, 0, 0, 0, 0, 9, EQ, SRCH);
  check("SRCH miss BD", 0, s2());
  check("SRCH miss S#8", 0x00, status(8));
  check("SRCH miss S#9", 0xFF, status(9));

  cmd(5, 3, 0, 0, 0, 0, 9, EQ | DIX, SRCH);
  check("SRCH miss left BD", 0, s2());
  check("SRCH miss left S#8", 0xFF, status(8));
  check("SRCH miss left S#9", 0xFF, status(9));

  cmd(9, 3, 0, 0, 0, 0, 5, EQ | DIX, SRCH);
  check("SRCH left BD", BD, s2());
  check("SRCH left S#8", 7, status(8));
  status(9);

  V(0) = 0x5A;
  cmd(1, 0, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT S#7", 0x0A, status(7));
  check("POINT CE", 0, s2() & CE);
}

static void g5Specifics(void)
{
  scope = "G5";
  clearVram();
  setMode(&MODES[1]);

  V(0) = 0xE4;
  cmd(1, 0, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT 1", 2, status(7));
  cmd(3, 0, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT 3", 0, status(7));
  cmd(0, 0, 3, 0, 0, 0, 2, 0, PSET | OR);
  check("PSET OR", 0xE6, V(0));

  cmd(0, 0, 0, 2, 3, 1, 0x5D, 0, HMMV);
  check("HMMV NX<4 line", 0x5D, V(2 * 128 + 127));
  check("HMMV NX<4 next", 0, V(3 * 128));

  cmd(0, 0, 510, 4, 0, 1, 0x02, 0, LMMV);
  check("LMMV NX=0 clip", 0x0A, V(4 * 128 + 127));
  check("LMMV NX=0 left", 0, V(4 * 128 + 126));

  setup(0, 0, 8, 1, 8, 2, 0x11, 0, HMMC);
  reg(44, 0x22);
  reg(44, 0x33);
  reg(44, 0x44);
  check("HMMC 1", 0x11, V(128 + 2));
  check("HMMC 2", 0x22, V(128 + 3));
  check("HMMC 3", 0x33, V(256 + 2));
  check("HMMC 4", 0x44, V(256 + 3));
  check("HMMC done", 0, s2() & CE);
}

static void planar(void)
{
  scope = "G7";
  clearVram();
  setMode(&MODES[3]);

  for (unsigned x = 0; x < 8; ++x) V(((x & 1) << 16) | (x >> 1)) = (uint8_t)(0x10 + x);
  cmd(0, 0, 100, 3, 4, 1, 0, 0, HMMM);
  check("HMMM 100", 0x10, V(434));
  check("HMMM 101", 0x11, V(0x10000 + 434));
  check("HMMM 102", 0x12, V(435));
  check("HMMM 103", 0x13, V(0x10000 + 435));
  check("HMMM 104", 0, V(436));

  cmd(3, 0, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT odd", 0x13, status(7));

  cmd(0, 0, 0, 511, 2, 2, 0x66, 0, HMMV);
  check("HMMV 511", 0x66, V(511 * 128));
  check("HMMV 511 odd", 0x66, V(0x10000 + 511 * 128));
  check("HMMV wraps to 0", 0x66, V(0));
  check("HMMV wrap DY", 513, regPair(38));

  scope = "G6";
  clearVram();
  setMode(&MODES[2]);
  cmd(0, 0, 5, 2, 4, 1, 0x0C, 0, LMMV);
  check("LMMV 5", 0x0C, V(257));
  check("LMMV 6,7", 0xCC, V(0x10000 + 257));
  check("LMMV 8", 0xC0, V(258));

  V(0x10000 + 257) = 0x9E;
  cmd(7, 2, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT 7", 0x0E, status(7));
  cmd(6, 2, 0, 0, 0, 0, 0, 0, POINT);
  check("POINT 6", 0x09, status(7));
}

static void expansion(void)
{
  scope = "exp";
  clearVram();
  setMode(&MODES[0]);

#if PICO9918_EXP_RAM
  V(0x20000) = 0xAB;
  cmd(0, 0, 0, 1, 2, 1, 0, MXS, HMMM);
  check("HMMM MXS", 0xAB, V(128));
  cmd(0, 1, 2, 0, 2, 1, 0, MXD, HMMM);
  check("HMMM MXD", 0xAB, V(0x20000 + 1));
  check("HMMM MXD not main", 0, V(1));

  cmd(0, 0, 0, 600, 2, 1, 0x3C, MXD, HMMV);
  check("MXD wraps 512", 0x3C, V(0x20000 + 88 * 128));
  check("MXD main untouched", 0, V(600 * 128));

  V(0x20000 + 5 * 128 + 4) = 0x07;
  cmd(0, 5, 0, 0, 0, 0, 7, EQ | MXD, SRCH);
  check("SRCH MXD BD", BD, s2());
  check("SRCH MXD S#8", 9, status(8));
  status(9);
  cmd(0, 5, 0, 0, 0, 0, 7, EQ | MXS, SRCH);
  check("SRCH MXS is main", 0, s2());

  cmd(9, 5, 0, 0, 0, 0, 0, MXS, POINT);
  check("POINT MXS", 7, status(7));

  setMode(&MODES[3]);
  cmd(0, 0, 3, 1, 0, 0, 0x5E, MXD, PSET);
  check("G7 PSET MXD", 0x5E, V(0x20081));
  check("G7 PSET MXD main", 0, V(0x10081));
#else
  cmd(0, 0, 0, 0, 0, 0, 0, MXS, POINT);
  check("POINT no exp", 0xFF, status(7));
  cmd(0, 0, 0, 0, 2, 1, 0x3C, MXD, HMMV);
  check("HMMV no exp", 0, V(0));
#endif
}

static void control(void)
{
  scope = "control";
  clearVram();
  setMode(&MODES[0]);

  setup(0, 0, 0, 0, 0, 0, 0x11, 0, HMMV);
  check("HMMV running", CE, s2() & CE);
  step(300);
  reg(46, 0);
  check("STOP CE", 0, s2() & CE);
  check("STOP step", 0, step(1));
  check("STOP wrote", 0x11, V(128 + 127));
  check("STOP stopped", 0, V(3 * 128));
  check("STOP DY", 2, regPair(38));
  check("STOP NY", 1022, regPair(42));

  setup(0, 0, 0, 0, 2, 1, 0x22, 0, 0x10);
  check("invalid", 0, s2() & CE);
  check("invalid wrote", 0x11, V(0));

  setup(0, 0, 0, 0, 2, 2, 0x55, 0, HMMC);
  check("HMMC wait", 0x55, V(0));
  check("HMMC step waits", 1, step(100));
  check("HMMC no extra", 0x11, V(128));
  reg(46, 0);

  clearVram();
  reg(0, 0x00);
  reg(1, 0x50);
  setup(0, 0, 0, 0, 2, 1, 0x77, 0, HMMV);
  check("text CE", 0, s2() & CE);
  step(100);
  check("text no write", 0, V(0));

  setMode(&MODES[0]);
  setup(0, 0, 0, 0, 0, 4, 0x77, 0, HMMV);
  reg(0, 0x00);
  check("mode change aborts", 0, step(100));
  check("mode change CE", 0, s2() & CE);
}

static void tiBoot(void)
{
  static const uint8_t console[8] = {0x00, 0x20, 0xF0, 0x0E, 0xF9, 0x86, 0xF8, 0xF7};

  scope = "ti boot";
  for (uint8_t r = 0; r < 8; ++r) reg(r, console[r]);
  check("R#2 narrow", 0x00, TMS_REGISTER(tms9918, 2));
  check("R#4 narrow", 0x01, TMS_REGISTER(tms9918, 4));
  check("R#5 narrow", 0x06, TMS_REGISTER(tms9918, 5));
  check("R#6 narrow", 0x00, TMS_REGISTER(tms9918, 6));

  for (uint8_t r = 8; r < PICO9918_V9938_REG_CMD; ++r)
    if (r != PICO9918_V9938_REG_VRAM_PAGE) reg(r, 0);
  reg(14, 0);
  reg(15, 0x10);
  reg(0, 0x87);
  check("R#2 narrow after strays", 0x00, TMS_REGISTER(tms9918, 2));
  check("R#0 stray M4 dropped", 0x02, TMS_REGISTER(tms9918, 0));
  reg(0, 0);

  reg(14, 1);
  check("R#2 wide", 0x70, TMS_REGISTER(tms9918, 2));
  check("R#4 wide", 0x39, TMS_REGISTER(tms9918, 4));
  check("R#5 wide", 0x86, TMS_REGISTER(tms9918, 5));
  check("R#6 wide", 0x38, TMS_REGISTER(tms9918, 6));

  reg(0, 0x04);
  for (uint8_t r = 0; r < 8; ++r) reg(r, console[r]);
  check("R#2 narrow after T2", 0x00, TMS_REGISTER(tms9918, 2));
  check("R#4 narrow after T2", 0x01, TMS_REGISTER(tms9918, 4));
  check("R#5 narrow after T2", 0x06, TMS_REGISTER(tms9918, 5));
  check("R#6 narrow after T2", 0x00, TMS_REGISTER(tms9918, 6));

  reg(14, 0);
  check("R#2 narrow on page 0", 0x00, TMS_REGISTER(tms9918, 2));
  reg(PICO9918_V9938_REG_CMD, 0);
  check("R#2 wide again", 0x70, TMS_REGISTER(tms9918, 2));
  check("R#6 wide again", 0x38, TMS_REGISTER(tms9918, 6));
}

static void f18aBlock(void)
{
  scope = "f18a block";
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_F18A_MODE] = PICO9918_F18A_BLOCK;
  reg(1, 0x40);

  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  check("blocked unlock", 0, PICO9918_UNLOCKED(tms9918));
  check("blocked R57 leaves R#1", 0x40, TMS_REGISTER(tms9918, TMS_REG_1));

  reg(57, PICO9918_R57_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  check("key unlocks", 1, PICO9918_UNLOCKED(tms9918));

  reg(57, 0);
  check("relock", 0, PICO9918_UNLOCKED(tms9918));
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_F18A_MODE] = PICO9918_F18A_ALLOW;
}

static void addressCarry(void)
{
  scope = "address carry";
  clearVram();
  reg(14, 0);
  reg(0, 0x04);
  reg(1, 0x50);

  pico9918_write_port(PICO9918_INST 1, 0xFF);
  pico9918_write_port(PICO9918_INST 1, 0x7F);
  pico9918_write_port(PICO9918_INST 0, 0x11);
  pico9918_write_port(PICO9918_INST 0, 0x22);
  check("write at >3FFF", 0x11, V(0x3FFF));
  check("run carries to >4000", 0x22, V(0x4000));
  check("R#14 unchanged", 0, TMS_REGISTER(tms9918, PICO9918_V9938_REG_VRAM_PAGE));

  pico9918_write_port(PICO9918_INST 1, 0x00);
  pico9918_write_port(PICO9918_INST 1, 0x40);
  pico9918_write_port(PICO9918_INST 0, 0x33);
  check("next address in bank 0", 0x33, V(0));
  check("bank 1 untouched", 0x22, V(0x4000));
}

/* TABLE: a GPU program at >4000 that copies the 14-byte block at >4020 to R#32-R#45's place and
   triggers it with R#46's byte from >403E, then idles
     >4000  LI   R1,>8020        >4004  LI   R2,>4020       >4008  LI  R3,7
     >400C  MOV  *R2+,*R1+       >400E  DEC  R3             >4010  JNE >400C
     >4012  MOVB @>403E,@>8010   >4018  IDLE */
static const uint8_t GPU_CMD_PROGRAM[] = {0x02, 0x01, 0x80, 0x20, 0x02, 0x02, 0x40, 0x20, 0x02, 0x03, 0x00,
                                          0x07, 0xCC, 0x72, 0x06, 0x03, 0x16, 0xFD, 0xD8, 0x20, 0x40, 0x3E,
                                          0x80, 0x10, 0x03, 0x40};

#define GPU_BLOCK(I) (PICO9918_DMA_PORTS(tms9918)[PICO9918_MAP_V9938_CMD_BLOCK - 0x8000 + (I)])

static void gpuCommand(const uint8_t block[14], uint8_t cmd)
{
  memcpy(&tms9918->vram.bytes[0x4000], GPU_CMD_PROGRAM, sizeof(GPU_CMD_PROGRAM));
  memcpy(&tms9918->vram.bytes[0x4020], block, 14);
  if ((cmd >> 4) == 1 || (cmd >> 4) >= 4)
  {
    for (unsigned i = 0; i < 12; i += 2)
    {
      tms9918->vram.bytes[0x4020 + i]     = block[i + 1];
      tms9918->vram.bytes[0x4020 + i + 1] = block[i];
    }
  }
  tms9918->vram.bytes[0x403E] = cmd;
  reg(54, 0x40);
  reg(55, 0x00);
  pico9918_gpu_step(PICO9918_INST_ONLY);
}

static void hybrid(void)
{
  scope = "hybrid";
  pico9918_v9938_t* const v = &tms9918->v9938;

  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  check("a doubled plain unlock is the F18A", 1, PICO9918_UNLOCKED(tms9918));
  check("and not the hybrid", 0, tms9918->v9938Hybrid);
  reg(57, 0);

  reg(54, 0x40);
  reg(55, 0x00);
  check("R#55 ignored while locked", 0, tms9918->restart);

  reg(57, PICO9918_R57_HYBRID_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  check("key and one unlock is not yet the hybrid", 0, tms9918->v9938Hybrid);
  reg(57, PICO9918_R57_UNLOCK);
  check("key and two unlocks is the hybrid", 1, tms9918->v9938Hybrid);
  check("the hybrid stays locked", 0, PICO9918_UNLOCKED(tms9918));
  check("the V9938 still answers", 1, PICO9918_V9938_ACTIVE(tms9918));
  reg(57, PICO9918_R57_UNLOCK);
  check("a repeated unlock keeps the hybrid", 1, tms9918->v9938Hybrid);
  reg(57, 0);
  check("any other R57 value leaves it", 0, tms9918->v9938Hybrid);

  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_F18A_MODE] = PICO9918_F18A_BLOCK;
  reg(57, PICO9918_R57_HYBRID_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  check("blocked by the F18A mode", 0, tms9918->v9938Hybrid);
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_F18A_MODE] = PICO9918_F18A_ALLOW;
  reg(57, 0);

  clearVram();
  reg(1, 0x00);
  reg(0, 0x0E);
  reg(9, 0x80);
  reg(1, 0x40);
  reg(57, PICO9918_R57_HYBRID_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);

  /* a host HMMC left waiting for its second byte, which the GPU's command must not disturb */
  reg(17, 36);
  const uint8_t host[] = {200, 0, 150, 0, 4, 0, 2, 0, 0x11, 0};
  for (unsigned i = 0; i < sizeof(host); ++i) pico9918_write_port(PICO9918_INST 3, host[i]);
  reg(46, HMMC);
  const pico9918_v9938_cmd_t before = v->cmd;

  const uint8_t line[14] = {0, 0, 0, 0, 10, 0, 20, 0, 30, 0, 10, 0, 0x5A, 0};
  tms9918->gpuCmdDebt = 0;
  gpuCommand(line, LINE);
  check("a PRO's time for the LINE, owed", 103315, (unsigned)tms9918->gpuCmdDebt);
  check("paid as instructions at 10M a second", 64, pico9918_v9938_cmd_pay(PICO9918_INST 1000));
  check("the part of one left owing", 915, (unsigned)tms9918->gpuCmdDebt);
  check("a budget caps the payment", 0, pico9918_v9938_cmd_pay(PICO9918_INST 0));
  tms9918->gpuCmdDebt = 103315;
  pico9918_gpu_step_n(PICO9918_INST 1000);
  check("an idle slice pays what a stopped program left owing", 915, (unsigned)tms9918->gpuCmdDebt);
  tms9918->gpuCmdDebt = 0;

  check("trigger cleared", 0, PICO9918_DMA_PORTS(tms9918)[PICO9918_MAP_V9938_CMD_TRIGGER - 0x8000]);
  check("GPU at idle", 0, TMS_REGISTER(tms9918, PICO9918_REG_GPU_CONTROL));
  unsigned dots = 0;
  for (uint32_t a = 0; a < 0x4000; ++a) dots += (V(a) == 0x5A) + (V(0x10000 + a) == 0x5A);
  check("LINE dots", 31, dots);
  check("LINE start, planar", 0x5A, V((20u * 256 + 10) >> 1));
  check("LINE end, planar", 0x5A, V((30u * 256 + 40) >> 1));
  check("end DY in the block", 30, GPU_BLOCK(7));
  check("R#46's place cleared to the logical op", 0, GPU_BLOCK(14));
  check("host command untouched", 0, memcmp(&before, &v->cmd, sizeof(before)));
  check("host CE still set", 1, v->cmd.ce);
  check("host TR still set", TR, v->cmd.status & TR);

  const uint8_t point[14] = {40, 0, 30, 0};
  gpuCommand(point, POINT);
  check("POINT colour in the block", 0x5A, GPU_BLOCK(16));

  static uint8_t hostVram[PICO9918_VRAM_BYTES];
  static const uint8_t modes[] = {0x06, 0x08, 0x0A, 0x0E};
  static const struct
  {
    uint8_t cmd, block[14];
  } same[] = {
    {HMMV, {0, 0, 0, 0, 3, 0, 5, 0, 11, 0, 4, 0, 0x33, 0}},
    {HMMV, {0, 0, 0, 0, 200, 0, 9, 1, 37, 0, 6, 0, 0x5C, DIX | DIY}},
    {HMMV, {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 192, 0, 0x81, 0}},
    {LINE, {0, 0, 0, 0, 7, 0, 20, 0, 90, 0, 33, 0, 0xA7, 0}},
    {LINE, {0, 0, 0, 0, 101, 0, 150, 0, 70, 0, 69, 0, 0x5E, MAJ | DIX | DIY}},
    {LINE, {0, 0, 0, 0, 240, 0, 44, 1, 60, 0, 3, 0, 0x3C, DIY}},
    {LINE, {0, 0, 0, 0, 30, 0, 2, 0, 9, 0, 1, 0, 0xFF, MAJ | DIY}},
    {LINE, {0, 0, 0, 0, 5, 0, 9, 0, 0, 0, 0, 0, 0x11, DIX}},
    {LINE | EOR, {0, 0, 0, 0, 7, 0, 20, 0, 90, 0, 33, 0, 0xA7, 0}},
    {LINE | NOT, {0, 0, 0, 0, 101, 0, 150, 0, 70, 0, 69, 0, 0x5E, MAJ | DIX | DIY}},
    {LINE | TIMP, {0, 0, 0, 0, 240, 0, 44, 1, 60, 0, 3, 0, 0x00, DIY}},
    {LINE | OR, {0, 0, 0, 0, 30, 0, 2, 0, 9, 0, 1, 0, 0xFF, MAJ | DIY}},
  };
  reg(46, 0);
  for (unsigned m = 0; m < sizeof(modes); ++m)
  {
    reg(0, modes[m]);
    for (unsigned f = 0; f < sizeof(same) / sizeof(same[0]); ++f)
    {
      clearVram();
      reg(17, 36);
      for (unsigned i = 4; i < 14; ++i) pico9918_write_port(PICO9918_INST 3, same[f].block[i]);
      reg(46, same[f].cmd);
      while (step(1u << 20))
      {
      }
      memcpy(hostVram, tms9918->vram.bytes, sizeof(hostVram));
      clearVram();
      gpuCommand(same[f].block, same[f].cmd);
      memset(&tms9918->vram.bytes[0x4000], 0, 0x40);
      memset(&hostVram[0x4000], 0, 0x40);
      check("GPU command matches the host's", 0, memcmp(hostVram, tms9918->vram.bytes, sizeof(hostVram)) != 0);
      check("GPU command end DY", TMS_REGISTER(tms9918, 38), GPU_BLOCK(7));
      check("GPU command end NY", TMS_REGISTER(tms9918, 42), GPU_BLOCK(11));
    }
  }
  reg(0, 0x0E);

  static const struct
  {
    uint8_t ends[14], line[14];
  } ends[] = {
    {{10, 0, 20, 0, 100, 0, 50, 0, 0, 0, 0, 0, 0x4C, 0}, {0, 0, 0, 0, 10, 0, 20, 0, 90, 0, 30, 0, 0x4C, 0}},
    {{100, 0, 50, 0, 10, 0, 20, 0, 0, 0, 0, 0, 0x4C, 0}, {0, 0, 0, 0, 100, 0, 50, 0, 90, 0, 30, 0, 0x4C, DIX | DIY}},
    {{40, 0, 10, 1, 45, 0, 200, 0, 0, 0, 0, 0, 0x93, 0}, {0, 0, 0, 0, 40, 0, 10, 1, 66, 0, 5, 0, 0x93, MAJ | DIY}},
    {{0, 1, 5, 0, 200, 0, 5, 0, 0, 0, 0, 0, 0x21, 0}, {0, 0, 0, 0, 0, 1, 5, 0, 56, 0, 0, 0, 0x21, DIX}},
    {{7, 0, 7, 0, 7, 0, 7, 0, 0, 0, 0, 0, 0xEE, 0}, {0, 0, 0, 0, 7, 0, 7, 0, 0, 0, 0, 0, 0xEE, 0}},
  };
  for (unsigned e = 0; e < sizeof(ends) / sizeof(ends[0]); ++e)
  {
    clearVram();
    gpuCommand(ends[e].line, LINE);
    memcpy(hostVram, tms9918->vram.bytes, sizeof(hostVram));
    const uint16_t dy = GPU_BLOCK(7);
    clearVram();
    gpuCommand(ends[e].ends, 0x10);
    memset(&tms9918->vram.bytes[0x4000], 0, 0x40);
    memset(&hostVram[0x4000], 0, 0x40);
    check("GPU line between two points matches its LINE", 0,
          memcmp(hostVram, tms9918->vram.bytes, sizeof(hostVram)) != 0);
    check("GPU line between two points end DY", dy, GPU_BLOCK(7));
  }

  static const int16_t params[] = {3, 0x4200, 0x4300, 0x4400, 16384, 0, -11585, -6270, -15137, 9000, 128, 96, 18};
  static const int16_t points[] = {1408, -3, 0, -700, 250, 1203, 0, 0, -1};
  clearVram();
  for (unsigned i = 0; i < sizeof(params) / 2; ++i)
  {
    tms9918->vram.bytes[0x4100 + 2 * i]     = (uint8_t)(params[i] >> 8);
    tms9918->vram.bytes[0x4100 + 2 * i + 1] = (uint8_t)params[i];
  }
  for (unsigned i = 0; i < sizeof(points) / 2; ++i)
  {
    tms9918->vram.bytes[0x4200 + 2 * i]     = (uint8_t)(points[i] >> 8);
    tms9918->vram.bytes[0x4200 + 2 * i + 1] = (uint8_t)points[i];
  }
  const uint8_t transform[14] = {0x41, 0x00};
  gpuCommand(transform, 0x20);
  for (unsigned i = 0; i < 3; ++i)
  {
    const int32_t x = points[3 * i], y = points[3 * i + 1], z = points[3 * i + 2];
    const int16_t ex = (int16_t)(128 + ((16384 * x - 11585 * z) >> 18));
    const int16_t ey = (int16_t)(96 + ((-6270 * x - 15137 * y + 9000 * z) >> 18));
    check("GPU transform X", (uint16_t)ex, (uint16_t)((V(0x4300 + 2 * i) << 8) | V(0x4301 + 2 * i)));
    check("GPU transform Y", (uint16_t)ey, (uint16_t)((V(0x4400 + 2 * i) << 8) | V(0x4401 + 2 * i)));
  }

  static const uint8_t edgeTables[] = {
    0xFF, 0, [0x100] = 0x50, 0, 0, 2, 0, 0, 0, 1, 0, 2, 0, 4, 0, 1, 0, 1, 0x90, 4, 0, 0, 0, 1, 0, 0,
    [0x200] = 0, 3, 0x46, 0, 0x43, 0, 0x44, 0, 0x45, 0, 1, 0, 0, 0, 0, 0, 0, 255, 0, 191};
  static uint8_t vramBefore[sizeof(hostVram)];
  memcpy(&tms9918->vram.bytes[0x4500], edgeTables, sizeof(edgeTables));
  memcpy(vramBefore, tms9918->vram.bytes, sizeof(vramBefore));
  const uint8_t edgeList[14] = {0x47, 0x00};
  gpuCommand(edgeList, 0x30);
  memcpy(hostVram, tms9918->vram.bytes, sizeof(hostVram));
  memcpy(tms9918->vram.bytes, vramBefore, sizeof(vramBefore));
  for (unsigned i = 0; i < 2; ++i)
  {
    const unsigned a = i ? 2 : 0, b = i ? 0 : 1, colour = i ? 9 : 5;
    const unsigned x1 = (V(0x4300 + 2 * a) << 8) | V(0x4301 + 2 * a), y1 = ((V(0x4400 + 2 * a) << 8) | V(0x4401 + 2 * a)) + 256;
    const unsigned x2 = (V(0x4300 + 2 * b) << 8) | V(0x4301 + 2 * b), y2 = ((V(0x4400 + 2 * b) << 8) | V(0x4401 + 2 * b)) + 256;
    const uint8_t ends[14] = {(uint8_t)x1, (uint8_t)(x1 >> 8), (uint8_t)y1, (uint8_t)(y1 >> 8), (uint8_t)x2,
                              (uint8_t)(x2 >> 8), (uint8_t)y2, (uint8_t)(y2 >> 8), 0, 0, 0, 0, (uint8_t)colour, 0};
    gpuCommand(ends, 0x10);
  }
  memset(&tms9918->vram.bytes[0x4000], 0, 0x40);
  memset(&hostVram[0x4000], 0, 0x40);
  check("GPU edge list matches its edges drawn one by one", 0,
        memcmp(hostVram, tms9918->vram.bytes, sizeof(hostVram)) != 0);
  check("GPU edge list drew something", 1, memcmp(vramBefore + 0x10000, tms9918->vram.bytes + 0x10000, 0x10000) != 0 ||
                                               memcmp(vramBefore, tms9918->vram.bytes, 0x4000) != 0);

  static const int16_t clipPoints[][2] = {{-50, 10}, {50, 10}, {-20, -5}, {-10, -30}, {100, 180}, {300, 250}};
  static const uint16_t clipWords[] = {0x3000, 2, 0, 0, 0x3004, 6, 0, 0, 0x3008, 10, 0, 0,
                                       3, 0x4600, 0x4300, 0x4400, 0x4500, 0, 0, 0, 255, 191};
  clearVram();
  for (unsigned i = 0; i < 6; ++i)
  {
    tms9918->vram.bytes[0x4300 + 2 * i]     = (uint8_t)(clipPoints[i][0] >> 8);
    tms9918->vram.bytes[0x4301 + 2 * i]     = (uint8_t)clipPoints[i][0];
    tms9918->vram.bytes[0x4400 + 2 * i]     = (uint8_t)(clipPoints[i][1] >> 8);
    tms9918->vram.bytes[0x4401 + 2 * i]     = (uint8_t)clipPoints[i][1];
  }
  for (unsigned i = 0; i < sizeof(clipWords) / 2; ++i)
  {
    const uint32_t at                 = (i < 12) ? 0x4600 + 2 * i : 0x4700 + 2 * (i - 12);
    tms9918->vram.bytes[at]     = (uint8_t)(clipWords[i] >> 8);
    tms9918->vram.bytes[at + 1] = (uint8_t)clipWords[i];
  }
  tms9918->vram.bytes[0x4500] = 0xFF;
  gpuCommand(edgeList, 0x30);
#define G7_PIXEL(X, Y) V((((X) & 1) << 16) | (((Y) * 256 + (X)) >> 1))
  check("clipped at the left: first pixel", 3, G7_PIXEL(0, 10));
  check("clipped at the left: last pixel", 3, G7_PIXEL(50, 10));
  check("clipped at the left: nothing past it", 0, G7_PIXEL(51, 10));
  check("clipped at the left: no wrap to the right", 0, G7_PIXEL(255, 10) | G7_PIXEL(206, 10));
  check("clipped at the right and bottom: start", 3, G7_PIXEL(100, 180));
  check("clipped at the right and bottom: end on the last row", 3, G7_PIXEL(131, 191));
  check("clipped at the right and bottom: nothing below", 0, G7_PIXEL(131, 192) | G7_PIXEL(132, 192));
#undef G7_PIXEL

  const uint8_t hmmc[14] = {0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 0x77, 0};
  gpuCommand(hmmc, HMMC);
  check("a transfer from the GPU is refused", 0, V(0));

  reg(46, 0);
  reg(57, 0);
}

static void putWords(uint32_t at, const int16_t* w, unsigned n)
{
  for (unsigned i = 0; i < n; ++i)
  {
    V(at + 2 * i)     = (uint8_t)((uint16_t)w[i] >> 8);
    V(at + 2 * i + 1) = (uint8_t)w[i];
  }
}

static int16_t getWord(uint32_t at)
{
  return (int16_t)((V(at) << 8) | V(at + 1));
}

static void gpuCall(uint8_t trigger, uint16_t params)
{
  const uint8_t block[14] = {(uint8_t)(params >> 8), (uint8_t)params};
  gpuCommand(block, trigger);
}

static unsigned countColour(const vmode_t* m, unsigned x0, unsigned y0, unsigned x1, unsigned y1, uint8_t c)
{
  unsigned n = 0;
  for (unsigned y = y0; y <= y1; ++y)
    for (unsigned x = x0; x <= x1; ++x) n += pixGet(m, x, y) == c;
  return n;
}

static void gpuFunctions(void)
{
  scope = "gpu functions";
  const vmode_t* const g4 = &MODES[0];
  const vmode_t* const g7 = &MODES[3];

  clearVram();
  setMode(g7);
  reg(9, 0x80);
  reg(57, PICO9918_R57_HYBRID_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);

  const uint8_t none[14] = {0};
  gpuCommand(none, 0x01);
  check("INFO magic", 0x9938, (GPU_BLOCK(0) << 8) | GPU_BLOCK(1));
  check("INFO version", 2, (GPU_BLOCK(2) << 8) | GPU_BLOCK(3));
  check("INFO functions", 0x7E, (GPU_BLOCK(4) << 8) | GPU_BLOCK(5));

  static const int16_t project[] = {3,     0x4200, 0x4300, 0x4400, 0x4500, 16384, 0,   0,  0, 16384, 0,
                                    0,     0,      16384,  0,      0,      100,   128, 96, 64, 10};
  static const int16_t points3d[] = {50, -25, 0, 10, 10, -95, 0, 0, 100};
  putWords(0x4100, project, sizeof(project) / 2);
  putWords(0x4200, points3d, sizeof(points3d) / 2);
  gpuCall(0x02, 0x4100);
  check("PROJECT X", 160, (uint16_t)getWord(0x4300));
  check("PROJECT Y", 80, (uint16_t)getWord(0x4400));
  check("PROJECT Z", 100, (uint16_t)getWord(0x4500));
  check("PROJECT behind the near plane", 0x8000, (uint16_t)getWord(0x4302));
  check("PROJECT far point X", 128, (uint16_t)getWord(0x4304));
  check("PROJECT far point Y", 96, (uint16_t)getWord(0x4404));
  check("PROJECT far point Z", 200, (uint16_t)getWord(0x4504));

  static const int16_t faces[] = {3, 0x4700, 0x4800, 0x4900, 0x4A00};
  static const int16_t faceList[] = {0, 2, 4, 0, 4, 2, 0, 2, 6};
  static const int16_t fx[] = {10, 20, 10, -32768}, fy[] = {10, 10, 20, 0};
  putWords(0x4600, faces, 5);
  putWords(0x4700, faceList, 9);
  putWords(0x4800, fx, 4);
  putWords(0x4900, fy, 4);
  memset(&V(0x4A00), 0x55, 3);
  gpuCall(0x03, 0x4600);
  check("FACES clockwise is shown", 0xFF, V(0x4A00));
  check("FACES anticlockwise is hidden", 0, V(0x4A01));
  check("FACES behind is hidden", 0, V(0x4A02));

  static const int16_t rectX[] = {10, 20, 20, 10, 15}, rectY[] = {10, 10, 15, 15, 40};
  static const int16_t polys[] = {(7 << 12) | 0xA0 | 4, 0, 0, 2, 4, 6, (5 << 12) | 3, 1, 0, 2, 8};
  int16_t fill[]               = {2, 0x4700, 0x4800, 0x4900, 0x4A00, 0, 0, 0, 255, 191, 0};
  clearVram();
  putWords(0x4700, polys, sizeof(polys) / 2);
  putWords(0x4800, rectX, 5);
  putWords(0x4900, rectY, 5);
  V(0x4A00) = 0xFF;
  putWords(0x4100, fill, sizeof(fill) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL rectangle inside", 11 * 6, countColour(g7, 10, 10, 20, 15, 0xA7));
  check("FILL rectangle edges", 0, pixGet(g7, 9, 12) | pixGet(g7, 21, 12) | pixGet(g7, 15, 9) | pixGet(g7, 15, 16));
  check("FILL skips a hidden face", 0, countColour(g7, 0, 16, 40, 45, 5));

  fill[4] = 0;
  clearVram();
  putWords(0x4700, polys, sizeof(polys) / 2);
  putWords(0x4800, rectX, 5);
  putWords(0x4900, rectY, 5);
  putWords(0x4100, fill, sizeof(fill) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL with no flags draws every polygon", 1, countColour(g7, 0, 16, 40, 45, 5) > 0);

  fill[0] = 1;
  fill[6] = 12;
  fill[7] = 11;
  fill[8] = 18;
  fill[9] = 13;
  clearVram();
  putWords(0x4700, polys, sizeof(polys) / 2);
  putWords(0x4800, rectX, 5);
  putWords(0x4900, rectY, 5);
  putWords(0x4100, fill, sizeof(fill) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL clipped to the box", 7 * 3, countColour(g7, 0, 0, 40, 45, 0xA7));
  check("FILL clipped corner", 0xA7, pixGet(g7, 12, 11));

  fill[5]  = 0;
  fill[6]  = 0;
  fill[7]  = 0;
  fill[8]  = 255;
  fill[9]  = 191;
  fill[10] = 3;
  putWords(0x4100, fill, sizeof(fill) / 2);
  clearVram();
  putWords(0x4700, polys, sizeof(polys) / 2);
  putWords(0x4800, rectX, 5);
  putWords(0x4900, rectY, 5);
  putWords(0x4100, fill, sizeof(fill) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL by XOR", 11 * 6, countColour(g7, 10, 10, 20, 15, 0xA7));
  gpuCall(0x04, 0x4100);
  check("FILL by XOR twice undoes it", 0, countColour(g7, 10, 10, 20, 15, 0xA7));

  setMode(g4);
  static const int16_t oddX[] = {11, 20, 20, 11};
  fill[10] = 0;
  clearVram();
  putWords(0x4700, polys, 6);
  putWords(0x4800, oddX, 4);
  putWords(0x4900, rectY, 4);
  putWords(0x4100, fill, sizeof(fill) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL in G4 inside, the low nibble", 5 * 6, countColour(g4, 11, 10, 20, 15, 7));
  check("and the high nibble, dithered", 5 * 6, countColour(g4, 11, 10, 20, 15, 0xA));
  check("FILL in G4 leaves the odd neighbours", 0, pixGet(g4, 10, 12) | pixGet(g4, 21, 12));

  static const int16_t solid[] = {(7 << 12) | 4, 0, 0, 2, 4, 6}, leftX[] = {-5, 4, 4, -5};
  int16_t wide[]               = {1, 0x4700, 0x4800, 0x4900, 0, 0, -100, 0, 255, 191, 0};
  clearVram();
  putWords(0x4700, solid, 6);
  putWords(0x4800, leftX, 4);
  putWords(0x4900, rectY, 4);
  putWords(0x4100, wide, sizeof(wide) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL past the left edge stops at it", 5 * 6, countColour(g4, 0, 10, 4, 15, 7));
  check("FILL past the left edge draws nothing else", 5 * 6, countColour(g4, 0, 0, 255, 127, 7));

  wide[6]  = 0;
  wide[10] = 2;
  clearVram();
  putWords(0x4700, polys, 6);
  putWords(0x4800, oddX, 4);
  putWords(0x4900, rectY, 4);
  putWords(0x4100, wide, sizeof(wide) / 2);
  gpuCall(0x04, 0x4100);
  check("FILL dithers by a logical op too, even row", 0x7A, (pixGet(g4, 12, 10) << 4) | pixGet(g4, 13, 10));
  check("FILL dithers by a logical op too, odd row", 0xA7, (pixGet(g4, 12, 11) << 4) | pixGet(g4, 13, 11));
  setMode(g7);

  static const int16_t plot[] = {3, 0x4800, 0x4900, 0x4A00, 9, 0, 0, 0, 255, 191, 0};
  static const int16_t px[] = {5, 300, -32768}, py[] = {5, 5, 6};
  clearVram();
  putWords(0x4100, plot, sizeof(plot) / 2);
  putWords(0x4800, px, 3);
  putWords(0x4900, py, 3);
  V(0x4A00) = 3;
  gpuCall(0x06, 0x4100);
  check("POINTS colour table", 3, pixGet(g7, 5, 5));
  check("POINTS clipped and behind", 1, countColour(g7, 0, 0, 255, 8, 0) == 256 * 9 - 1);
  putWords(0x4106, (const int16_t[]){0}, 1);
  gpuCall(0x06, 0x4100);
  check("POINTS one colour", 9, pixGet(g7, 5, 5));

  static uint8_t separate[PICO9918_VRAM_BYTES];
  static const int16_t chainList[] = {0x04, 0x4100, 0x00C0, 0x4300, 0x05, 0x4400, 0x06, 0x4200, 0};
  static const int16_t chainPlot[] = {1, 0x4800, 0x4900, 0, 12, 0, 0, 0, 255, 191, 0};
  fill[0] = 1;
  clearVram();
  putWords(0x4700, polys, sizeof(polys) / 2);
  putWords(0x4800, rectX, 5);
  putWords(0x4900, rectY, 5);
  putWords(0x4100, fill, sizeof(fill) / 2);
  putWords(0x4200, chainPlot, sizeof(chainPlot) / 2);
  putWords(0x4400, chainList, sizeof(chainList) / 2);
  gpuCall(0x04, 0x4100);
  gpuCall(0x06, 0x4200);
  memcpy(separate, tms9918->vram.bytes, sizeof(separate));
  memset(tms9918->vram.bytes, 0, 0x4000);
  memset(tms9918->vram.bytes + 0x10000, 0, 0x4000);
  gpuCall(0x05, 0x4400);
  memset(&tms9918->vram.bytes[0x4000], 0, 0x40);
  memset(&separate[0x4000], 0, 0x40);
  check("CHAIN matches its functions run one by one", 0, memcmp(separate, tms9918->vram.bytes, sizeof(separate)) != 0);
  check("CHAIN drew", 11 * 6 - 1, countColour(g7, 10, 10, 20, 15, 0xA7));

  reg(57, 0);
}

#define PROBE (pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_MDE1_PROBE])

static void mde1Probe(void)
{
  scope = "mde1 probe";

  PROBE = 32;
  for (unsigned i = 0; i < 32; ++i)
  {
    const uint8_t p = (uint8_t)((i * 7 + (i >> 2)) & 3);
    pico9918_write_port(PICO9918_INST p, p);
  }
  check("every port named", PICO9918_MDE1_PASS, PROBE);

  reg(7, 0x0A);
  check("writes resume after a pass", 0x0A, TMS_REGISTER(tms9918, 7));

  PROBE = 4;
  for (uint8_t p = 0; p < 4; ++p) pico9918_write_port(PICO9918_INST p, p == 3 ? 0 : p);
  check("one wrong port", PICO9918_MDE1_FAIL, PROBE);

  PROBE = 8;
  for (uint8_t i = 0; i < 8; ++i) pico9918_write_port(PICO9918_INST i & 1, i & 3);
  check("MODE1 stuck low", PICO9918_MDE1_FAIL, PROBE);

  PROBE = 8;
  for (uint8_t i = 0; i < 8; ++i) pico9918_write_port(PICO9918_INST 2 | (i & 1), i & 3);
  check("MODE1 stuck high", PICO9918_MDE1_FAIL, PROBE);

  PROBE = 8;
  for (uint8_t i = 0; i < 8; ++i) pico9918_write_port(PICO9918_INST (i & 3) ^ 2, i & 3);
  check("MODE1 active low", PICO9918_MDE1_INVERTED, PROBE);

  PROBE = 2;
  reg(7, 0x22);
  check("armed writes are swallowed", 0x0A, TMS_REGISTER(tms9918, 7));

  PROBE = 0;
}

#define MDE1 (pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_MDE1_MODE])

static void mde1Disabled(void)
{
  scope = "mde1 disabled";

  MDE1 = PICO9918_MDE1_DISABLED;
  pico9918_write_port(PICO9918_INST 3, 0x0B);
  pico9918_write_port(PICO9918_INST 3, 0x87);
  check("port 3 is a register write", 0x0B, TMS_REGISTER(tms9918, 7));

  pico9918_write_port(PICO9918_INST 3, 0x00);
  pico9918_write_port(PICO9918_INST 3, 0x40);
  pico9918_write_port(PICO9918_INST 2, 0x5A);
  check("port 2 is a data write", 0x5A, V(0));

  MDE1 = PICO9918_MDE1_ACTIVE_HIGH;
}

static void bitmapLayer(void)
{
  scope = "F18A bitmap layer";
  reg(57, 0);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  check("unlocked as the F18A", 1, PICO9918_UNLOCKED(tms9918) && !tms9918->v9938Hybrid);

  reg(31, PICO9918_R31_BML_ENABLE);
  reg(32, 0x40);
  reg(35, 64);
  reg(36, 32);

  clearVram();
  const uint8_t hmmv[14] = {0, 0, 0, 0, 2, 0, 3, 0, 10, 0, 2, 0, 0x03, 0};
  gpuCommand(hmmv, HMMV);
  check("HMMV first byte", 0x0F, V(0x1000 + 3 * 16));
  check("HMMV middle", 0xFF, V(0x1000 + 3 * 16 + 1));
  check("HMMV last byte", 0xFF, V(0x1000 + 4 * 16 + 2));
  check("HMMV ends", 0x00, V(0x1000 + 4 * 16 + 3));
  check("HMMV row above", 0x00, V(0x1000 + 2 * 16 + 1));

  clearVram();
  const uint8_t right[14] = {0, 0, 0, 0, 60, 0, 31, 0, 10, 0, 3, 0, 0x02, 0};
  gpuCommand(right, HMMV);
  check("clipped at the layer's right", 0xAA, V(0x1000 + 31 * 16 + 15));
  check("not into the next row", 0x00, V(0x1000 + 32 * 16));
  check("clipped at the layer's bottom", 0x00, V(0x1000 + 32 * 16 + 15));

  clearVram();
  const uint8_t line[14] = {0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0x01, 0};
  gpuCommand(line, 0x10);
  check("line, 2bpp", 0x5555, (V(0x1000) << 8) | V(0x1001));
  check("line ends", 0x00, V(0x1002));

  clearVram();
  const uint8_t offLeft[14] = {0xF6, 0xFF, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0x01, 0};
  gpuCommand(offLeft, 0x10);
  check("line from off the left starts at the edge", 0x5555, (V(0x1000) << 8) | V(0x1001));
  check("and does not wrap to the right", 0x00, V(0x1002) | V(0x100F));

  reg(31, PICO9918_R31_BML_ENABLE | PICO9918_R31_BML_FAT);
  clearVram();
  const uint8_t fat[14] = {0, 0, 1, 0, 3, 0, 1, 0, 0, 0, 0, 0, 0x0A, 0};
  gpuCommand(fat, 0x10);
  check("line, fat 4bpp", 0xAAAA, (V(0x1000 + 16) << 8) | V(0x1000 + 17));

  reg(57, 0);
  clearVram();
  memcpy(&tms9918->vram.bytes[0x4000], GPU_CMD_PROGRAM, sizeof(GPU_CMD_PROGRAM));
  memcpy(&tms9918->vram.bytes[0x4020], fat, 14);
  tms9918->vram.bytes[0x403E] = 0x10;
  PICO9918_DMA_PORTS(tms9918)[PICO9918_MAP_V9938_CMD_TRIGGER - 0x8000] = 0x10;
  pico9918_v9938_cmd_gpu(PICO9918_INST_ONLY);
  check("locked, the trigger draws nothing", 0x00, V(0x1000 + 16));
}

static void setBase(uint8_t base)
{
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE] = base;
  pico9918_config_apply_now(PICO9918_INST true);
  check("base applied", base, tms9918->vdpBase);
}

static void v9958Registers(void)
{
  scope = "v9958 registers";

  check("V9938 S#1 ID", 0x00, status(1) & 0x3E);
  reg(25, 0xFF);
  reg(27, 0xFF);
  check("V9938 ignores R#25", 0x00, TMS_REGISTER(tms9918, 25));
  check("V9938 ignores R#27", 0x00, TMS_REGISTER(tms9918, 27));

#if !PICO9918_V9958_BASE
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE] = PICO9918_BASE_V9958;
  pico9918_config_apply_now(PICO9918_INST true);
  check("no V9958 in this build", PICO9918_BASE_TMS9918, tms9918->vdpBase);
  setBase(PICO9918_BASE_V9938);
#else
  setBase(PICO9918_BASE_V9958);
  check("V9958 S#1 ID", 0x04, status(1) & 0x3E);

  reg(24, 0xFF);
  reg(25, 0xFF);
  reg(26, 0xFF);
  reg(27, 0xFF);
  check("R#24 does not exist", 0x00, TMS_REGISTER(tms9918, 24));
  check("R#25 mask", 0x7F, TMS_REGISTER(tms9918, 25));
  check("R#26 mask", 0x3F, TMS_REGISTER(tms9918, 26));
  check("R#27 mask", 0x07, TMS_REGISTER(tms9918, 27));

  reg(17, 25);
  pico9918_write_port(PICO9918_INST 3, 0x00);
  pico9918_write_port(PICO9918_INST 3, 0x15);
  check("R#25 through port 3", 0x00, TMS_REGISTER(tms9918, 25));
  check("R#26 through port 3", 0x15, TMS_REGISTER(tms9918, 26));

  setBase(PICO9918_BASE_V9938);
  check("reset clears R#26", 0x00, TMS_REGISTER(tms9918, 26));
  check("V9938 S#1 ID again", 0x00, status(1) & 0x3E);
#endif
}

static const vmode_t NON_BITMAP = {"V9958 CMD in G1", 0x00, 8, 256, false};

static void v9958Commands(void)
{
  scope = "v9958 CMD";
  clearVram();
  setMode(&NON_BITMAP);

  reg(25, 0x40);
  setup(0, 0, 0, 0, 2, 1, 0x3C, 0, HMMV);
  check("V9938 runs no command in G1", 0, s2() & CE);
  check("V9938 VRAM untouched", 0, V(0));

#if PICO9918_V9958_BASE
  setBase(PICO9918_BASE_V9958);
  setMode(&NON_BITMAP);
  setup(0, 0, 0, 0, 2, 1, 0x3C, 0, HMMV);
  check("CMD clear runs no command in G1", 0, s2() & CE);
  check("CMD clear VRAM untouched", 0, V(0));

  reg(25, 0x40);
  everyMode(&NON_BITMAP);

  scope = "v9958 CMD";
  clearVram();
  cmd(0, 0, 4, 600, 2, 1, 0x5D, 0, HMMV);
  check("rows wrap at 512", 0x5D, V(88 * 256 + 4));

#if PICO9918_EXP_RAM
  cmd(0, 0, 4, 300, 2, 1, 0x6E, MXD, HMMV);
  check("MXD rows wrap at 256", 0x6E, V(0x20000 + 44 * 256 + 4));
  check("MXD main untouched", 0, V(300 * 256 + 4));
#endif

  scope = "v9958 CMD from the GPU";
  reg(57, PICO9918_R57_HYBRID_KEY);
  reg(57, PICO9918_R57_UNLOCK);
  reg(57, PICO9918_R57_UNLOCK);
  check("hybrid on the V9958", 1, tms9918->v9938Hybrid);
  clearVram();
  const uint8_t whole[14] = {0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 2, 0, 0x5A, 0};
  gpuCommand(whole, HMMV);
  check("whole rows: above", 0x00, V(255));
  check("whole rows: first", 0x5A, V(256));
  check("whole rows: last", 0x5A, V(3 * 256 - 1));
  check("whole rows: below", 0x00, V(3 * 256));
  const uint8_t part[14] = {0, 0, 0, 0, 4, 0, 5, 0, 3, 0, 2, 0, 0x69, 0};
  gpuCommand(part, HMMV);
  check("part rows: left", 0x00, V(6 * 256 + 3));
  check("part rows: first", 0x69, V(6 * 256 + 4));
  check("part rows: last", 0x69, V(6 * 256 + 6));
  check("part rows: right", 0x00, V(6 * 256 + 7));
  reg(57, 0);

  reg(25, 0x00);
  setBase(PICO9918_BASE_V9938);
#endif
}

int main(void)
{
  pico9918_init();
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_VDP_BASE] = PICO9918_BASE_V9938;
  pico9918_config(PICO9918_INST_ONLY)[PICO9918_CONF_MDE1_MODE] = PICO9918_MDE1_ACTIVE_HIGH;
  pico9918_config_apply_now(PICO9918_INST true);
  if (tms9918->vdpBase != PICO9918_BASE_V9938)
  {
    printf("FAIL: the V9938 base did not apply\n");
    return 1;
  }

  tiBoot();
  f18aBlock();
  addressCarry();
  mde1Probe();
  mde1Disabled();
  for (unsigned i = 0; i < 4; ++i) everyMode(&MODES[i]);
  logicalOps();
  g4Specifics();
  g5Specifics();
  planar();
  expansion();
  control();
  hybrid();
  gpuFunctions();
  bitmapLayer();
  v9958Registers();
  v9958Commands();

  if (failures)
  {
    printf("v9938cmd: %d failure(s)\n", failures);
    return 1;
  }
  printf("v9938cmd: all passed\n");
  return 0;
}
