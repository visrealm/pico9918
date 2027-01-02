/**
 * \file
 * \brief pico9918-core - V9938 base: the command engine
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Behaviour follows the Yamaha V9938 Technical Data Book, and openMSX where the book
 * is silent.
 */

#include "impl/pico9918_priv.h"
#include "gpu/gpu.h"

#include <string.h>

#if PICO9918_V9938_BASE

/** \brief the address of expansion RAM on a build without it */
#define CMD_NO_ADDR 0xFFFFFFFFu

/* R#45 ARG */
#define ARG_MAJ 0x01
#define ARG_EQ  0x02
#define ARG_DIX 0x04
#define ARG_DIY 0x08
#define ARG_MXS 0x10
#define ARG_MXD 0x20

/* SX, SY, DY and NY are the low byte of a pair */
#define REG_SX  32
#define REG_SY  34
#define REG_DY  38
#define REG_NY  42
#define REG_CLR 44

/** \brief R#46's command codes, its high nibble */
enum
{
  OP_POINT = 0x4,
  OP_PSET,
  OP_SRCH,
  OP_LINE,
  OP_LMMV,
  OP_LMMM,
  OP_LMCM,
  OP_LMMC,
  OP_HMMV,
  OP_HMMM,
  OP_YMMM,
  OP_HMMC,
};

/** \brief LMCM, LMMC and HMMC, the commands the host feeds or drains a byte at a time */
#define IS_TRANSFER(OP) ((0x8C00u >> (OP)) & 1)

#if PICO9918_GPU_BUDGETED
enum
{
  COST_CALL,
  COST_HMMV,
  COST_HMMV_ROW,
  COST_HMMV_BYTE,
  COST_FULL,
  COST_FULL_BYTE,
  COST_UNITS,
  COST_UNIT,
  COST_LINE,
  COST_DOT,
  COST_TRANSFORM,
  COST_TRANSFORM_POINT,
  COST_PROJECT,
  COST_PROJECT_POINT,
  COST_FACES,
  COST_FACE,
  COST_FILL,
  COST_POLY,
  COST_ROW,
  COST_BYTE,
  COST_EDGES,
  COST_EDGE,
  COST_POINTS,
  COST_PLOT,
  COST_COUNT
};

/* a board's time for each part of a GPU-issued command at 352MHz, in 1/16 ns, from test/live/cmdcost.py */
static const uint16_t gpuCost[2][COST_COUNT] = {
  /* PICO9918, RP2040 */
  {14960, 39408, 4722, 22, 43648, 24, 39136, 12170, 36080, 3438, 11104, 5285, 18784, 11011, 5152, 9987, 24704,
   42603, 14192, 37, 20752, 25373, 20016, 7219},
  /* PICO9918 PRO, RP2350 */
  {8848, 24096, 2696, 29, 26224, 26, 24208, 7416, 20656, 2381, 7472, 2656, 12144, 4877, 4320, 5768, 16768, 20443,
   8381, 40, 14160, 14288, 13776, 4946},
};

#if PICO9918_BUILD_RUNTIME_CHIP
#define GPU_COST_TIER (tms9918->chip != PICO9918_CHIP_PICO9918)
#else
#define GPU_COST_TIER 1
#endif
static void gpuCharge(PICO9918_INST_ARG uint32_t kind, uint32_t n)
{
  const uint64_t cost = (uint64_t)gpuCost[GPU_COST_TIER][kind] * n;
  tms9918->gpuCmdDebt += cost;
  tms9918->gpuCmdCharged += cost;
}
#define GPU_COST(K, N) gpuCharge(PICO9918_INST (K), (N))

uint32_t pico9918_v9938_cmd_pay(PICO9918_INST_ARG uint32_t budget)
{
  const uint64_t perInstruction = GPU_COST_TIER ? 16000 / (PICO9918_GPU_IPS_PRO / 1000000)
                                                : 16000 / (PICO9918_GPU_IPS_CLASSIC / 1000000);
  const uint64_t owed = tms9918->gpuCmdDebt / perInstruction;
  const uint32_t paid = (owed < budget) ? (uint32_t)owed : budget;
  tms9918->gpuCmdDebt -= paid * perInstruction;
  return paid;
}
#else
#define GPU_COST(K, N) ((void)0)
#endif

/**
 * \brief frame ticks a unit takes: a byte for the H commands, a dot for the rest
 *
 * rows: blanked, without and with sprites
 * columns: SRCH LINE LMMV LMMM LMCM LMMC HMMV HMMM YMMM
 */
static const uint16_t unitCost[3][9] = {
  {295, 369, 295, 390, 0, 0, 149, 278, 205},
  {352, 440, 352, 400, 0, 0, 178, 290, 217},
  {390, 488, 390, 537, 0, 0, 186, 377, 331},
};

#if PICO9918_V9958_BASE
/** \brief G4, G5, G6, the V9958's non-bitmap layout and G7, by cmdMode less 3 */
static const struct
{
  uint8_t pshift; /**< pixels per byte as a shift */
  uint8_t planar; /**< interleaved across the two 64KB banks */
  uint8_t yshift; /**< a row's bytes as a shift */
  uint16_t xmask; /**< X wraps here */
} modeShape[5] = {{1, 0, 7, 255}, {2, 0, 7, 511}, {1, 1, 7, 511}, {0, 0, 8, 255}, {0, 1, 7, 255}};

#define CMD_NON_BITMAP 6
#define ROW_SHIFT(C)   ((C)->yshift)

/** \brief R#0's M5 M4 M3 in G4, G5, G6 and G7, CMD_NON_BITMAP elsewhere under the V9958's R#25 CMD, else 0 */
static PICO9918_NOINLINE uint8_t __time_critical_func(cmdMode)(PICO9918_INST_ONLY_ARG)
{
  if (!(TMS_REGISTER(tms9918, TMS_REG_1) & 0x18))
  {
    const uint8_t m = (TMS_REGISTER(tms9918, TMS_REG_0) >> 1) & 7;
    if ((0xB8 >> m) & 1) return m;
  }

  /* TRAP: no base test. Only a V9958 stores R#25, and the V9938 reset clears it */
  return (TMS_REGISTER(tms9918, PICO9918_V9958_REG_CTRL) & PICO9918_V9958_R25_CMD) ? CMD_NON_BITMAP : 0;
}

/** \brief the byte holding pixel (x, y), in VRAM or with \p ext in expansion RAM */
static inline uint32_t addrOf(const pico9918_v9938_cmd_t* c, uint32_t x, uint32_t y, bool ext)
{
  const uint32_t b   = (x & c->xmask) >> c->pshift;
  const uint32_t row = (b >> c->planar) | (y << c->yshift);
  if (!ext) return ((b & c->planar) << 16) | (row & (0x1FFFFu >> c->planar));
#if PICO9918_EXP_RAM
  return 0x20000u | (row & 0xFFFFu);
#else
  return CMD_NO_ADDR;
#endif
}
#else
/** \brief G4, G5, G6 and G7, by R#0's M5 M4 M3 less 3 */
static const struct
{
  uint8_t pshift; /**< pixels per byte as a shift */
  uint8_t planar; /**< interleaved across the two 64KB banks */
  uint16_t xmask; /**< X wraps here */
} modeShape[5] = {{1, 0, 255}, {2, 0, 511}, {1, 1, 511}, {0, 0, 0}, {0, 1, 255}};

#define ROW_SHIFT(C) 7

/** \brief R#0's M5 M4 M3 in G4, G5, G6 and G7, else 0: commands only run in the bitmap modes */
static inline uint8_t cmdMode(PICO9918_INST_ONLY_ARG)
{
  if (TMS_REGISTER(tms9918, TMS_REG_1) & 0x18) return 0;
  const uint8_t m = (TMS_REGISTER(tms9918, TMS_REG_0) >> 1) & 7;
  return ((0xB8 >> m) & 1) ? m : 0;
}

/** \brief the byte holding pixel (x, y), in VRAM or with \p ext in expansion RAM */
static inline uint32_t addrOf(const pico9918_v9938_cmd_t* c, uint32_t x, uint32_t y, bool ext)
{
  const uint32_t b = (x & c->xmask) >> c->pshift;
  if (!ext) return ((b & c->planar) << 16) | (b >> c->planar) | ((y & (1023u >> c->planar)) << 7);
#if PICO9918_EXP_RAM
  return 0x20000u | (b >> c->planar) | ((y & 511u) << 7);
#else
  return CMD_NO_ADDR;
#endif
}
#endif

/** \brief the shape of the cmdMode \p mode */
static inline void setShape(pico9918_v9938_cmd_t* c, uint8_t mode)
{
  c->pshift = modeShape[mode - 3].pshift;
  c->planar = modeShape[mode - 3].planar;
#if PICO9918_V9958_BASE
  c->yshift = modeShape[mode - 3].yshift;
#endif
  c->xmask  = modeShape[mode - 3].xmask;
  c->cmask  = (uint8_t)(0xFF >> (8 - (8 >> c->pshift)));
}

/** \brief where row \p y starts, in VRAM or in each bank */
static inline uint32_t rowAddr(const pico9918_v9938_cmd_t* c, uint32_t y)
{
  return (y << ROW_SHIFT(c)) & (0x1FFFFu >> c->planar);
}

/** \brief a byte, 0xFF where nothing is there */
static inline uint8_t get(PICO9918_INST_ARG uint32_t a)
{
  return (a == CMD_NO_ADDR) ? 0xFF : tms9918->vram.bytes[a];
}

/** \brief write a byte, dropped where nothing is there */
static inline void put(PICO9918_INST_ARG uint32_t a, uint8_t value)
{
  if (a != CMD_NO_ADDR) tms9918->vram.bytes[a] = value;
}

/** \brief how far pixel \p x sits up its byte; the leftmost pixel is in the high bits */
static inline uint32_t pixelShift(const pico9918_v9938_cmd_t* c, uint32_t x)
{
  return (~x & ((1u << c->pshift) - 1)) << (3 - c->pshift);
}

/** \brief pixel (x, y)'s colour */
static inline uint8_t point(PICO9918_INST_ARG const pico9918_v9938_cmd_t* c, uint32_t x, uint32_t y, bool ext)
{
  const uint32_t a = addrOf(c, x, y, ext);
  if (a == CMD_NO_ADDR) return 0xFF;
  return (uint8_t)((tms9918->vram.bytes[a] >> pixelShift(c, x)) & c->cmask);
}

/** \brief combine colour \p sc into pixel \p x of byte \p a by the logical op */
PICO9918_INLINE_HOT void plot(PICO9918_INST_ARG const pico9918_v9938_cmd_t* c, uint32_t a, uint32_t x, uint8_t sc)
{
  /* the T ops leave the pixel alone where the source is colour 0 */
  if (a == CMD_NO_ADDR || ((c->logop & 8) && !sc)) return;

  const uint32_t sh = pixelShift(c, x);
  const uint8_t old = tms9918->vram.bytes[a];
  const uint8_t dc  = (uint8_t)(old >> sh);
  uint8_t r;
  switch (c->logop & 7)
  {
  case 0: r = sc; break;
  case 1: r = sc & dc; break;
  case 2: r = sc | dc; break;
  case 3: r = sc ^ dc; break;
  case 4: r = (uint8_t)~sc; break;
  default: return;
  }
  tms9918->vram.bytes[a] = (uint8_t)((old & ~(c->cmask << sh)) | ((r & c->cmask) << sh));
}

/** \brief combine colour \p sc into pixel (x, y) by the logical op */
static inline void pset(PICO9918_INST_ARG const pico9918_v9938_cmd_t* c, uint32_t x, uint32_t y, bool ext,
                        uint8_t sc)
{
  plot(PICO9918_INST c, addrOf(c, x, y, ext), x, sc);
}

/** \brief R#32-R#46 of context \p c: the host's in the register file, the GPU's in its block */
static inline uint8_t* cmdRegs(PICO9918_INST_ARG const pico9918_v9938_cmd_t* c)
{
  return (c == &tms9918->v9938.cmd) ? &TMS_REGISTER(tms9918, REG_SX)
                                    : PICO9918_DMA_PORTS(tms9918) + (PICO9918_MAP_V9938_CMD_BLOCK - 0x8000);
}

/** \brief end the command, leaving SY, DY and NY in the registers where it stopped */
static inline void finish(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  uint8_t* const r = cmdRegs(PICO9918_INST c);

  if (c->op)
  {
    const uint16_t ny = c->ny & 0x3FF;

    r[REG_SY - REG_SX]     = (uint8_t)c->sy;
    r[REG_SY - REG_SX + 1] = (uint8_t)((c->sy >> 8) & 3);
    r[REG_DY - REG_SX]     = (uint8_t)c->dy;
    r[REG_DY - REG_SX + 1] = (uint8_t)((c->dy >> 8) & 3);
    r[REG_NY - REG_SX]     = (uint8_t)ny;
    r[REG_NY - REG_SX + 1] = (uint8_t)(ny >> 8);
  }
  r[PICO9918_V9938_REG_CMD - REG_SX] &= 0x0F;

  /* TRAP: op clears before CE, so CE never reads clear while core 0 can still step */
  c->op = 0;
  PICO9918_CROSS_CORE_FENCE();
  c->ce = 0;
}

/** \brief the next dot or byte along the row, then the next row; false after the last */
static inline bool nextUnit(pico9918_v9938_cmd_t* c)
{
  c->asx = (uint16_t)(c->asx + c->xstep);
  c->adx = (uint16_t)(c->adx + c->xstep);
  if (--c->anx) return true;

  c->sy += c->systep;
  c->dy += c->dystep;
  --c->ny;
  c->asx = c->sx;
  c->adx = c->dx;
  c->anx = c->nx;
  return --c->lines != 0;
}

/** \brief one dot of LINE; asx is the error term, NX the long side and NY the short */
static inline bool lineUnit(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  const uint16_t ppl = (uint16_t)(c->xmask + 1);

  pset(PICO9918_INST c, c->adx, (uint32_t)c->dy, c->arg & ARG_MXD, c->color & c->cmask);

  /* X major: a step in X every dot, in Y when the error wraps */
  if (!(c->arg & ARG_MAJ))
  {
    c->adx = (uint16_t)(c->adx + c->xstep);
    if (c->anx++ == c->nx || (c->adx & ppl)) return false;
    if (c->asx < c->ny)
    {
      c->asx = (uint16_t)(c->asx + c->nx);
      c->dy += c->dystep;
      if (c->dy < 0) return false;
    }
    c->asx = (uint16_t)((c->asx - c->ny) & 1023);
    return true;
  }

  /* Y major */
  c->dy += c->dystep;
  if (c->dy < 0) return false;
  if (c->asx < c->ny)
  {
    c->asx = (uint16_t)(c->asx + c->nx);
    c->adx = (uint16_t)(c->adx + c->xstep);
  }
  c->asx = (uint16_t)((c->asx - c->ny) & 1023);
  return !(c->anx++ == c->nx || (c->adx & ppl));
}

/** \brief one dot, or a byte for the H commands, of a command core 0 steps; false when it ends */
static bool PICO9918_IN_FLASH_FUNC(unit)(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  const bool mxs = c->arg & ARG_MXS, mxd = c->arg & ARG_MXD;

  switch (c->op)
  {
  case OP_SRCH:
  {
    /* EQ set stops on the colour, clear on the first pixel that is not it */
    const bool eq = (point(PICO9918_INST c, c->asx, (uint32_t)c->sy, mxd) == (c->color & c->cmask));
    if (eq == ((c->arg & ARG_EQ) != 0))
    {
      c->status |= PICO9918_V9938_S2_BD;
      return false;
    }
    c->asx     = (uint16_t)(c->asx + c->xstep);
    c->borderX = c->asx;
    return !(c->asx & (c->xmask + 1));
  }
  case OP_LINE: return lineUnit(PICO9918_INST c);
  case OP_LMMV: pset(PICO9918_INST c, c->adx, (uint32_t)c->dy, mxd, c->color & c->cmask); break;
  case OP_LMMM:
    pset(PICO9918_INST c, c->adx, (uint32_t)c->dy, mxd, point(PICO9918_INST c, c->asx, (uint32_t)c->sy, mxs));
    break;
  case OP_HMMV: put(PICO9918_INST addrOf(c, c->adx, (uint32_t)c->dy, mxd), c->color); break;
  case OP_HMMM:
    put(PICO9918_INST addrOf(c, c->adx, (uint32_t)c->dy, mxd),
        get(PICO9918_INST addrOf(c, c->asx, (uint32_t)c->sy, mxs)));
    break;
  case OP_YMMM:
    put(PICO9918_INST addrOf(c, c->adx, (uint32_t)c->dy, mxd),
        get(PICO9918_INST addrOf(c, c->adx, (uint32_t)c->sy, mxd)));
    break;

  /* TRAP: the host bus IRQ can STOP or replace the command mid-step, and a transfer is the IRQ's to run */
  default: return IS_TRANSFER(c->op);
  }
  return nextUnit(c);
}

/** \brief one unit of a command the host feeds or drains; false when it ends */
static bool __time_critical_func(transferUnit)(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  switch (c->op)
  {
  case OP_LMCM: c->color = point(PICO9918_INST c, c->asx, (uint32_t)c->sy, c->arg & ARG_MXS); break;
  case OP_LMMC: pset(PICO9918_INST c, c->adx, (uint32_t)c->dy, c->arg & ARG_MXD, c->color & c->cmask); break;
  default: put(PICO9918_INST addrOf(c, c->adx, (uint32_t)c->dy, c->arg & ARG_MXD), c->color); break;
  }
  return nextUnit(c);
}

/** \brief NX, in bytes for the H commands, cut so neither \p a nor \p b runs off the line; 0 is the whole line */
static inline uint16_t clipX(const pico9918_v9938_cmd_t* c, uint16_t a, uint16_t b, uint16_t n, uint8_t s)
{
  const uint16_t ppl = (uint16_t)((c->xmask + 1) >> s);

  a >>= s;
  b >>= s;
  n >>= s;
  if (a >= ppl || b >= ppl) return 1;
  if (!n) n = ppl;

  const uint16_t lim =
    (c->arg & ARG_DIX) ? (uint16_t)((a < b ? a : b) + 1) : (uint16_t)(ppl - (a > b ? a : b));
  return n < lim ? n : lim;
}

/** \brief NY, cut so a DIY command stops at line 0; 0 is 1024 */
static inline uint16_t clipY(const pico9918_v9938_cmd_t* c, int32_t a, int32_t b, uint16_t n)
{
  if (!n) n = 1024;
  if (!(c->arg & ARG_DIY)) return n;

  const uint16_t lim = (uint16_t)((a < b ? a : b) + 1);
  return n < lim ? n : lim;
}

/** \brief the host wrote R#44 or read S#7: run a transfer's next unit, or hold it for one yet to start */
static PICO9918_NOINLINE void __time_critical_func(transferEvent)(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  c->pending = 1;
  if (!IS_TRANSFER(c->op)) return;

  c->pending = 0;
  if (!cmdMode(PICO9918_INST_ONLY) || !transferUnit(PICO9918_INST c)) finish(PICO9918_INST c);
}

/** \brief R#46 written: latch the parameters and start command \p value >> 4 */
static void __time_critical_func(start)(PICO9918_INST_ARG pico9918_v9938_cmd_t* c, uint8_t value)
{
  const uint8_t op   = value >> 4;
  const uint8_t mode = cmdMode(PICO9918_INST_ONLY);

  if (op < OP_POINT || !mode)
  {
    finish(PICO9918_INST c);
    return;
  }

  setShape(c, mode);

  const uint8_t* const r = cmdRegs(PICO9918_INST c);

  c->sx    = (uint16_t)(r[0] | ((r[1] & 1) << 8));
  c->sy    = r[2] | ((r[3] & 3) << 8);
  c->dx    = (uint16_t)(r[4] | ((r[5] & 1) << 8));
  c->dy    = r[6] | ((r[7] & 3) << 8);
  c->nx    = (uint16_t)(r[8] | ((r[9] & 3) << 8));
  c->ny    = (uint16_t)(r[10] | ((r[11] & 3) << 8));
  c->arg   = r[13];
  c->logop = value & 0x0F;

  const int8_t ystep = (c->arg & ARG_DIY) ? -1 : 1;

  c->xstep  = (c->arg & ARG_DIX) ? -1 : 1;
  c->systep = 0;
  c->dystep = 0;
  c->asx    = c->sx;
  c->adx    = c->dx;

  /* POINT and PSET are done at once */
  switch (op)
  {
  case OP_POINT:
    c->color = point(PICO9918_INST c, c->sx, (uint32_t)c->sy, c->arg & ARG_MXS);
    finish(PICO9918_INST c);
    return;
  case OP_PSET:
    pset(PICO9918_INST c, c->dx, (uint32_t)c->dy, c->arg & ARG_MXD, c->color & c->cmask);
    finish(PICO9918_INST c);
    return;
  case OP_SRCH: c->borderX = c->sx; break;
  case OP_LINE:
    c->asx    = (uint16_t)((((uint32_t)c->nx - 1) >> 1) & 1023);
    c->anx    = 0;
    c->dystep = ystep;
    break;
  default:
  {
    /* the block commands */
    const bool src    = op == OP_LMMM || op == OP_LMCM || op == OP_HMMM || op == OP_YMMM;
    const bool two    = op == OP_LMMM || op == OP_HMMM;
    const uint8_t s   = (op >= OP_HMMV) ? c->pshift : 0;
    const uint16_t xa = (op == OP_LMCM) ? c->sx : c->dx;
    const int32_t ya  = (op == OP_LMCM) ? c->sy : c->dy;

    /* the H commands move whole bytes, so X steps by the pixels in one */
    c->xstep  = (int8_t)(c->xstep * (1 << s));
    c->nx     = clipX(c, xa, two ? c->sx : xa, (op == OP_YMMM) ? 512 : c->nx, s);
    c->lines  = clipY(c, ya, src ? c->sy : ya, c->ny);
    c->anx    = c->nx;
    c->systep = src ? ystep : 0;
    c->dystep = (op != OP_LMCM) ? ystep : 0;
    if (IS_TRANSFER(op)) c->status |= PICO9918_V9938_S2_TR;
  }
  }

  /* TRAP: core 0 steps the command as soon as it sees op, so op is stored after everything it reads */
  c->ce = 1;
  PICO9918_CROSS_CORE_FENCE();
  c->op = op;

  if (op == OP_LMCM || (IS_TRANSFER(op) && c->pending)) transferEvent(PICO9918_INST c);
}

/** \brief a write to command register \p reg: R#44 feeds a transfer, R#46 starts a command */
void __time_critical_func(pico9918_v9938_cmd_write)(PICO9918_INST_ARG uint8_t reg, uint8_t value)
{
  pico9918_v9938_cmd_t* const c = &tms9918->v9938.cmd;

  if (reg == REG_CLR)
  {
    c->color = value;
    if (!c->op) c->status &= (uint8_t)~PICO9918_V9938_S2_TR;
    transferEvent(PICO9918_INST c);
  }
  else if (reg == PICO9918_V9938_REG_CMD)
  {
    start(PICO9918_INST c, value);
  }
}

/** \brief the host read S#7 or S#9: S#9 clears BD, S#7 drains a transfer */
void __time_critical_func(pico9918_v9938_cmd_status_read)(PICO9918_INST_ARG uint8_t reg)
{
  pico9918_v9938_cmd_t* const c = &tms9918->v9938.cmd;

  if (reg == 9)
  {
    c->status &= (uint8_t)~PICO9918_V9938_S2_BD;
    return;
  }
  if (!c->op) c->status &= (uint8_t)~PICO9918_V9938_S2_TR;
  transferEvent(PICO9918_INST c);
}

/* TRAP: in flash, so only the core and thread that write flash may call this - core 0's GPU loop on the board */
static bool PICO9918_IN_FLASH_FUNC(cmdRun)(PICO9918_INST_ARG pico9918_v9938_cmd_t* const c, uint32_t budget)
{
  const uint32_t produced = c->produced;

  if (IS_TRANSFER(c->op)) return true;
  if (!cmdMode(PICO9918_INST_ONLY))
  {
    finish(PICO9918_INST c);
    return false;
  }

  /* the display and sprites take VRAM slots, so a real V9938 runs commands slower with them on */
  uint32_t state = 0;
  if (TMS_REGISTER(tms9918, TMS_REG_1) & TMS_R1_DISP_ACTIVE)
    state = (TMS_REGISTER(tms9918, PICO9918_V9938_REG_MODE2) & PICO9918_V9938_R8_SPD) ? 1 : 2;

  const uint32_t cost = unitCost[state][c->op - OP_SRCH];
  uint32_t credit     = produced - c->spent;

  /* at most a frame banked, so a stalled core 0 cannot make it up in one burst */
  if (credit > PICO9918_V9938_FRAME_TICKS) credit = PICO9918_V9938_FRAME_TICKS;
  const uint32_t start = credit;

  bool running = true;
  while (budget-- && credit >= cost)
  {
    credit -= cost;
    if (!unit(PICO9918_INST c))
    {
      finish(PICO9918_INST c);
      running = false;
      break;
    }
  }
  c->spent = produced - credit;
  c->busy += start - credit;
  return running;
}

/** \brief HMMV to the end a row at a time, for the GPU, which has no hardware pace to keep */
static void PICO9918_IN_FLASH_FUNC(hmmvRows)(PICO9918_INST_ARG pico9918_v9938_cmd_t* c)
{
  const uint32_t n  = c->nx;
  const uint32_t b0 = ((c->dx & c->xmask) >> c->pshift) - ((c->xstep < 0) ? n - 1 : 0);

  const int32_t first = (c->dystep < 0) ? c->dy - c->lines + 1 : c->dy;
  const uint32_t rowShift = ROW_SHIFT(c);
  if (b0 == 0 && n == (1u << rowShift << c->planar) && first >= 0 &&
      (uint32_t)first + c->lines <= (0x20000u >> c->planar >> rowShift))
  {
    GPU_COST(COST_FULL, 1);
    GPU_COST(COST_FULL_BYTE, c->lines * n);
    uint8_t* const at = tms9918->vram.bytes + ((uint32_t)first << rowShift);
    memset(at, c->color, (uint32_t)c->lines << rowShift);
    if (c->planar) memset(at + 0x10000, c->color, (uint32_t)c->lines << rowShift);
    c->dy += c->dystep * c->lines;
    c->ny -= c->lines;
    c->lines = 0;
    return;
  }

  GPU_COST(COST_HMMV, 1);
  GPU_COST(COST_HMMV_ROW, c->lines);
  GPU_COST(COST_HMMV_BYTE, c->lines * n);
  for (; c->lines; --c->lines, --c->ny, c->dy += c->dystep)
  {
    uint8_t* const row = tms9918->vram.bytes + rowAddr(c, (uint32_t)c->dy);
    if (!c->planar)
    {
      memset(row + b0, c->color, n);
      continue;
    }
    const uint32_t even = b0 + (b0 & 1), odd = b0 | 1;
    if (even < b0 + n) memset(row + (even >> 1), c->color, (b0 + n - even + 1) >> 1);
    if (odd < b0 + n) memset(row + 0x10000 + (odd >> 1), c->color, (b0 + n - odd + 1) >> 1);
  }
}

/** \brief the GPU's own drawing: a command context, and the F18A bitmap layer when stride is set */
typedef struct
{
  pico9918_v9938_cmd_t c;
  uint32_t base;   /**< the layer's first byte */
  uint16_t stride; /**< bytes a row; 0 draws on the V9938's bitmap instead */
  uint16_t width;  /**< pixels a row */
  uint16_t rows;   /**< rows */
} gpu_draw_t;

/** \brief the byte holding pixel (x, y), CMD_NO_ADDR off the layer */
static inline uint32_t gpuAddr(const gpu_draw_t* g, uint32_t x, uint32_t y)
{
  if (!g->stride) return addrOf(&g->c, x, y, false);
  if (x >= g->width || y >= g->rows) return CMD_NO_ADDR;
  return (g->base + y * g->stride + (x >> g->c.pshift)) & 0x3FFF;
}

/** \brief pset kept out of line, so the GPU's drawing shares one copy of its logical-op table */
static void PICO9918_IN_FLASH_FUNC(gpuPset)(PICO9918_INST_ARG const gpu_draw_t* g, uint32_t x, uint32_t y,
                                            uint8_t colour)
{
  plot(PICO9918_INST & g->c, gpuAddr(g, x, y), x, colour);
}

/** \brief LINE to the end, for the GPU: lineUnit with what never changes held */
static void PICO9918_IN_FLASH_FUNC(lineDots)(PICO9918_INST_ARG gpu_draw_t* g)
{
  pico9918_v9938_cmd_t* const c = &g->c;
  uint8_t* const vram  = tms9918->vram.bytes;
  const uint32_t ps    = c->pshift, xmask = c->xmask, ppl = xmask + 1;
  const uint32_t cmask = c->cmask, col = c->color & cmask, nx = c->nx, ny = c->ny;
  const int32_t xstep  = c->xstep, dystep = c->dystep;
  const bool ymajor    = c->arg & ARG_MAJ;
  const uint8_t logop  = c->logop;
  uint32_t adx = c->adx, asx = c->asx, anx = c->anx;
  int32_t dy   = c->dy;
  GPU_COST(COST_DOT, nx + 1 - anx);

  for (;;)
  {
    const uint32_t a = gpuAddr(g, adx, (uint32_t)dy);
    if (logop)
    {
      gpuPset(PICO9918_INST g, adx, (uint32_t)dy, (uint8_t)col);
    }
    else if (a != CMD_NO_ADDR)
    {
      const uint32_t sh = (~adx & ((1u << ps) - 1)) << (3 - ps);
      vram[a]           = (uint8_t)((vram[a] & ~(cmask << sh)) | (col << sh));
    }

    if (!ymajor)
    {
      adx = (uint16_t)(adx + xstep);
      if (anx++ == nx || (adx & ppl)) break;
      if (asx < ny)
      {
        asx += nx;
        dy += dystep;
        if (dy < 0) break;
      }
      asx = (asx - ny) & 1023;
      continue;
    }
    dy += dystep;
    if (dy < 0) break;
    if (asx < ny)
    {
      asx += nx;
      adx = (uint16_t)(adx + xstep);
    }
    asx = (asx - ny) & 1023;
    if (anx++ == nx || (adx & ppl)) break;
  }
  c->adx = (uint16_t)adx;
  c->asx = (uint16_t)asx;
  c->anx = (uint16_t)anx;
  c->dy  = dy;
}

#define GPU_OP_EXT       0
#define GPU_OP_ENDS      1
#define GPU_OP_TRANSFORM 2
#define GPU_OP_EDGES     3

#define GPU_EXT_INFO    1
#define GPU_EXT_PROJECT 2
#define GPU_EXT_FACES   3
#define GPU_EXT_FILL    4
#define GPU_EXT_CHAIN   5
#define GPU_EXT_POINTS  6

#define GPU_API_VERSION 2
#define GPU_BEHIND      (-32768)
#define GPU_WORD(A)     ((int16_t)((v[(A) & 0xFFFF] << 8) | v[((A) + 1) & 0xFFFF]))
#define GPU_PUT(A, W)                                 \
  do                                                  \
  {                                                   \
    v[(A) & 0xFFFF]       = (uint8_t)((W) >> 8);      \
    v[((A) + 1) & 0xFFFF] = (uint8_t)(W);             \
  } while (0)

/*
 * The GPU functions' parameters, big-endian words in VRAM at the block's first word.
 * A clip box is four words: left, top, right, bottom, inclusive, before the Y offset.
 * GPU_BEHIND in a point's X marks it behind PROJECT's near plane: nothing using it is drawn.
 *
 * >2x TRANSFORM  +0 count  +2 points (x, y, z)  +4 X out  +6 Y out
 *                +8 X row, Y row, Q14  +20 X centre  +22 Y centre  +24 shift
 * >3x EDGES      +0 count  +2 edges  +4 X table  +6 Y table  +8 flags  +10 Y offset  +12 clip box
 *                edge: colour << 12 | point offset, point offset, face offset, face offset
 * >02 PROJECT    +0 count  +2 points (x, y, z)  +4 X out  +6 Y out  +8 Z out, 0 for none
 *                +10 X row, Y row, Z row, Q14  +28 X, Y, Z added  +34 X centre  +36 Y centre
 *                +38 focal length  +40 near Z
 * >03 FACES      +0 count  +2 faces  +4 X table  +6 Y table  +8 flags out, a byte a face
 *                face: three point offsets, clockwise on screen when it faces the viewer
 * >04 FILL       +0 count  +2 polygons  +4 X table  +6 Y table  +8 flags, 0 for none
 *                +10 Y offset  +12 clip box  +20 logical op
 *                polygon: colour low nibble << 12 | colour high nibble << 4 | point count,
 *                face offset, the point offsets; convex. In a 4-bit mode a nonzero high
 *                nibble makes it a pixel checkerboard of the two nibbles
 * >05 CHAIN      a list of trigger, parameters pairs, ended by a 0 trigger
 * >06 POINTS     +0 count  +2 X table  +4 Y table  +6 colours, a byte a point, 0 for none
 *                +8 colour  +10 Y offset  +12 clip box  +20 logical op
 */

/** \brief a context for the GPU's own drawing; false with no bitmap to draw on */
static bool PICO9918_IN_FLASH_FUNC(drawContext)(PICO9918_INST_ARG gpu_draw_t* g, uint8_t logop, uint8_t colour)
{
  pico9918_v9938_cmd_t* const c = &g->c;
  if (PICO9918_UNLOCKED(tms9918))
  {
    const uint8_t ctl = TMS_REGISTER(tms9918, PICO9918_REG_BML_CONTROL), w = TMS_REGISTER(tms9918, PICO9918_REG_BML_WIDTH);
    c->pshift  = (ctl & PICO9918_R31_BML_FAT) ? 1 : 2;
    c->cmask   = (ctl & PICO9918_R31_BML_FAT) ? 0x0F : 0x03;
    c->xmask   = 511;
    g->base    = (uint32_t)TMS_REGISTER(tms9918, PICO9918_REG_BML_BASE) << 6;
    g->stride  = w ? (uint16_t)((w + 3) >> 2) : 64;
    g->width   = (uint16_t)(g->stride << c->pshift);
    g->rows    = TMS_REGISTER(tms9918, PICO9918_REG_BML_HEIGHT);
  }
  else
  {
    const uint8_t mode = cmdMode(PICO9918_INST_ONLY);
    if (!mode) return false;
    setShape(c, mode);
  }
  c->logop = logop & 0x0F;
  c->color = colour & c->cmask;
  return true;
}

static void PICO9918_IN_FLASH_FUNC(readBox)(const uint8_t* v, uint32_t p, int32_t* box)
{
  for (uint32_t i = 0; i < 4; ++i) box[i] = GPU_WORD(p + 2 * i);
}

static inline int32_t clamp16(int32_t x)
{
  return (x < -32767) ? -32767 : (x > 32767) ? 32767 : x;
}

static void PICO9918_IN_FLASH_FUNC(transformPoints)(PICO9918_INST_ARG uint32_t p)
{
  uint8_t* const v = tms9918->vram.bytes;
  int32_t m[6];
  for (uint32_t i = 0; i < 6; ++i) m[i] = GPU_WORD(p + 8 + 2 * i);
  const int32_t cx = GPU_WORD(p + 20), cy = GPU_WORD(p + 22);
  const uint32_t shift = (uint32_t)GPU_WORD(p + 24) & 31;
  uint32_t src = (uint16_t)GPU_WORD(p + 2), ox = (uint16_t)GPU_WORD(p + 4), oy = (uint16_t)GPU_WORD(p + 6);
  GPU_COST(COST_TRANSFORM, 1);
  GPU_COST(COST_TRANSFORM_POINT, (uint16_t)GPU_WORD(p));

  for (uint32_t n = (uint16_t)GPU_WORD(p); n; --n, src += 6, ox += 2, oy += 2)
  {
    const int32_t x = GPU_WORD(src), y = GPU_WORD(src + 2), z = GPU_WORD(src + 4);
    const int32_t sx = cx + ((m[0] * x + m[1] * y + m[2] * z) >> shift);
    const int32_t sy = cy + ((m[3] * x + m[4] * y + m[5] * z) >> shift);
    GPU_PUT(ox, sx);
    GPU_PUT(oy, sy);
  }
}

static void PICO9918_IN_FLASH_FUNC(projectPoints)(PICO9918_INST_ARG uint32_t p)
{
  uint8_t* const v = tms9918->vram.bytes;
  int32_t m[12];
  for (uint32_t i = 0; i < 12; ++i) m[i] = GPU_WORD(p + 10 + 2 * i);
  const int32_t cx = GPU_WORD(p + 34), cy = GPU_WORD(p + 36), focal = GPU_WORD(p + 38);
  const int32_t nearZ = (GPU_WORD(p + 40) > 0) ? GPU_WORD(p + 40) : 1;
  uint32_t src = (uint16_t)GPU_WORD(p + 2), ox = (uint16_t)GPU_WORD(p + 4), oy = (uint16_t)GPU_WORD(p + 6);
  uint32_t oz = (uint16_t)GPU_WORD(p + 8);
  GPU_COST(COST_PROJECT, 1);
  GPU_COST(COST_PROJECT_POINT, (uint16_t)GPU_WORD(p));

  for (uint32_t n = (uint16_t)GPU_WORD(p); n; --n, src += 6, ox += 2, oy += 2, oz += oz ? 2 : 0)
  {
    const int32_t x = GPU_WORD(src), y = GPU_WORD(src + 2), z = GPU_WORD(src + 4);
    const int32_t px = ((m[0] * x + m[1] * y + m[2] * z) >> 14) + m[9];
    const int32_t py = ((m[3] * x + m[4] * y + m[5] * z) >> 14) + m[10];
    const int32_t pz = ((m[6] * x + m[7] * y + m[8] * z) >> 14) + m[11];
    int32_t sx = GPU_BEHIND, sy = GPU_BEHIND;
    if (pz >= nearZ)
    {
      sx = clamp16(cx + px * focal / pz);
      sy = clamp16(cy + py * focal / pz);
    }
    GPU_PUT(ox, sx);
    GPU_PUT(oy, sy);
    if (oz) GPU_PUT(oz, clamp16(pz));
  }
}

static void PICO9918_IN_FLASH_FUNC(faceFlags)(PICO9918_INST_ARG uint32_t p)
{
  uint8_t* const v  = tms9918->vram.bytes;
  const uint32_t sx = (uint16_t)GPU_WORD(p + 4), sy = (uint16_t)GPU_WORD(p + 6), fl = (uint16_t)GPU_WORD(p + 8);
  uint32_t f        = (uint16_t)GPU_WORD(p + 2);
  GPU_COST(COST_FACES, 1);
  GPU_COST(COST_FACE, (uint16_t)GPU_WORD(p));

  for (uint32_t n = (uint16_t)GPU_WORD(p), i = 0; i < n; ++i, f += 6)
  {
    const uint32_t a = (uint16_t)GPU_WORD(f), b = (uint16_t)GPU_WORD(f + 2), c = (uint16_t)GPU_WORD(f + 4);
    const int32_t ax = GPU_WORD(sx + a), ay = GPU_WORD(sy + a), bx = GPU_WORD(sx + b), by = GPU_WORD(sy + b);
    const int32_t cx = GPU_WORD(sx + c), cy = GPU_WORD(sy + c);
    const bool behind = ax == GPU_BEHIND || bx == GPU_BEHIND || cx == GPU_BEHIND;
    int32_t d[4]      = {bx - ax, cy - ay, by - ay, cx - ax};
    for (;;)
    {
      uint32_t big = 0;
      for (uint32_t k = 0; k < 4; ++k) big |= (uint32_t)(d[k] + 23170) > 46340;
      if (!big) break;
      for (uint32_t k = 0; k < 4; ++k) d[k] >>= 1;
    }
    v[(fl + i) & 0xFFFF] = (!behind && d[0] * d[1] > d[2] * d[3]) ? 0xFF : 0;
  }
}

/** \brief clip a line to \p box by Cohen-Sutherland; false where none of it is left */
static bool PICO9918_IN_FLASH_FUNC(clipLine)(int32_t* p, const int32_t* box)
{
  for (;;)
  {
    const uint32_t c1 = (p[0] < box[0]) | ((p[0] > box[2]) << 1) | ((p[1] < box[1]) << 2) | ((p[1] > box[3]) << 3);
    const uint32_t c2 = (p[2] < box[0]) | ((p[2] > box[2]) << 1) | ((p[3] < box[1]) << 2) | ((p[3] > box[3]) << 3);
    if (!(c1 | c2)) return true;
    if (c1 & c2) return false;

    int32_t* const q   = c1 ? p : p + 2;
    const uint32_t c   = c1 ? c1 : c2;
    const int32_t dx   = p[2] - p[0], dy = p[3] - p[1];
    const int32_t edge = (c & 1) ? box[0] : (c & 2) ? box[2] : (c & 4) ? box[1] : box[3];
    if (c & 3)
    {
      q[1] = p[1] + dy * (edge - p[0]) / dx;
      q[0] = edge;
    }
    else
    {
      q[0] = p[0] + dx * (edge - p[1]) / dy;
      q[1] = edge;
    }
  }
}

static void blockCommand(PICO9918_INST_ARG uint8_t* r, uint8_t value);

/** \brief ends \p e (X1, Y1, X2, Y2) made LINE's NX and NY in place of X2 and Y2; returns its ARG */
static uint8_t PICO9918_IN_FLASH_FUNC(lineShape)(int32_t* e)
{
  int32_t nx = e[2] - e[0], ny = e[3] - e[1];
  uint8_t arg = 0;

  if (nx < 0)
  {
    nx = -nx;
    arg |= ARG_DIX;
  }
  if (ny < 0)
  {
    ny = -ny;
    arg |= ARG_DIY;
  }
  if (ny > nx)
  {
    const int32_t t = nx;
    nx              = ny;
    ny              = t;
    arg |= ARG_MAJ;
  }
  e[2] = nx;
  e[3] = ny;
  return arg;
}

/** \brief the GPU's line from (SX, SY) to (DX, DY), made the LINE that draws it */
static void PICO9918_IN_FLASH_FUNC(endsToLine)(uint8_t* r, uint8_t* value)
{
  int32_t e[4]      = {r[0] | ((r[1] & 1) << 8), r[2] | ((r[3] & 3) << 8), r[4] | ((r[5] & 1) << 8), r[6] | ((r[7] & 3) << 8)};
  const uint8_t arg = lineShape(e);

  r[4]   = r[0];
  r[5]   = r[1];
  r[6]   = r[2];
  r[7]   = r[3];
  r[8]   = (uint8_t)e[2];
  r[9]   = (uint8_t)(e[2] >> 8);
  r[10]  = (uint8_t)e[3];
  r[11]  = (uint8_t)(e[3] >> 8);
  r[13]  = arg;
  *value = (uint8_t)((OP_LINE << 4) | (*value & 0x0F));
}

/** \brief the line between \p ends (X1, Y1, X2, Y2) in \p colour, as LINE draws it */
static void PICO9918_IN_FLASH_FUNC(drawLine)(PICO9918_INST_ARG gpu_draw_t* g, int32_t* ends, uint8_t colour)
{
  pico9918_v9938_cmd_t* const c = &g->c;
  const int32_t area[4] = {0, 0, g->stride ? g->width - 1 : (int32_t)c->xmask, g->stride ? g->rows - 1 : 1023};
  if (!clipLine(ends, area)) return;
  ends[0] &= 511;
  ends[1] &= 1023;
  ends[2] &= 511;
  ends[3] &= 1023;
  c->arg    = lineShape(ends);
  c->adx    = (uint16_t)ends[0];
  c->dy     = ends[1];
  c->nx     = (uint16_t)ends[2];
  c->ny     = (uint16_t)ends[3];
  c->xstep  = (c->arg & ARG_DIX) ? -1 : 1;
  c->dystep = (c->arg & ARG_DIY) ? -1 : 1;
  c->asx    = (uint16_t)((((uint32_t)c->nx - 1) >> 1) & 1023);
  c->anx    = 0;
  c->color  = colour & c->cmask;
  lineDots(PICO9918_INST g);
}

static void PICO9918_IN_FLASH_FUNC(drawEdges)(PICO9918_INST_ARG uint32_t p, uint8_t value)
{
  const uint8_t* const v = tms9918->vram.bytes;
  const uint32_t sx = (uint16_t)GPU_WORD(p + 4), sy = (uint16_t)GPU_WORD(p + 6), fl = (uint16_t)GPU_WORD(p + 8);
  const int32_t yoff = GPU_WORD(p + 10);
  int32_t box[4];
  readBox(v, p + 12, box);
  uint32_t e = (uint16_t)GPU_WORD(p + 2);
  GPU_COST(COST_EDGES, 1);

  gpu_draw_t g = {0};
  if (!drawContext(PICO9918_INST & g, value, 0)) return;

  for (uint32_t n = (uint16_t)GPU_WORD(p); n; --n, e += 8)
  {
    if (!(v[(fl + (uint16_t)GPU_WORD(e + 4)) & 0xFFFF] | v[(fl + (uint16_t)GPU_WORD(e + 6)) & 0xFFFF])) continue;

    const uint32_t a = (uint16_t)GPU_WORD(e), b = (uint16_t)GPU_WORD(e + 2) & 0x0FFF;
    int32_t ends[4]  = {GPU_WORD(sx + (a & 0x0FFF)), GPU_WORD(sy + (a & 0x0FFF)), GPU_WORD(sx + b), GPU_WORD(sy + b)};
    if (ends[0] == GPU_BEHIND || ends[2] == GPU_BEHIND || !clipLine(ends, box)) continue;

    ends[1] += yoff;
    ends[3] += yoff;
    GPU_COST(COST_EDGE, 1);
    drawLine(PICO9918_INST & g, ends, (uint8_t)(a >> 12));
  }
}

/** \brief \p n bytes of \p fill, short runs stored here rather than through a call */
PICO9918_INLINE_HOT void fillRun(uint8_t* at, uint8_t fill, uint32_t n)
{
  if (n > 15)
  {
    memset(at, fill, n);
    return;
  }

  /* TRAP: tested bits, not a switch: a switch's jump table is read-only data, which a copy_to_ram build puts in RAM */
  if (n & 8)
  {
    at[0] = at[1] = at[2] = at[3] = at[4] = at[5] = at[6] = at[7] = fill;
    at += 8;
  }
  if (n & 4)
  {
    at[0] = at[1] = at[2] = at[3] = fill;
    at += 4;
  }
  if (n & 2)
  {
    at[0] = at[1] = fill;
    at += 2;
  }
  if (n & 1) at[0] = fill;
}

/** \brief the context's colour in every pixel of a byte */
static inline uint8_t fillByte(const pico9918_v9938_cmd_t* c)
{
  return (uint8_t)(c->color * (0xFF / c->cmask));
}

/** \brief pixels \p x0 to \p x1 of row \p y in \p fill, the context's colour a byte, whole bytes at once */
PICO9918_INLINE_HOT void span(PICO9918_INST_ARG const gpu_draw_t* g, uint8_t fill, uint32_t x0, uint32_t x1, uint32_t y)
{
  const pico9918_v9938_cmd_t* const c = &g->c;
  if (g->stride)
  {
    if (y >= g->rows || x0 >= g->width) return;
    x1 = (x1 < g->width) ? x1 : g->width - 1u;
  }
  if (c->logop || x1 > c->xmask)
  {
    const uint32_t last = (1u << c->pshift) - 1, bpp = 8u >> c->pshift;
    for (uint32_t x = x0; x <= x1; ++x)
      gpuPset(PICO9918_INST g, x, y, (uint8_t)((fill >> ((last - (x & last)) * bpp)) & c->cmask));
    return;
  }

  uint8_t* const row  = tms9918->vram.bytes + (g->stride ? (g->base + y * g->stride) & 0x3FFF : rowAddr(c, y));
  const uint32_t ps   = c->pshift, last = (1u << ps) - 1, bpp = 8u >> ps, pl = c->planar;
  const uint8_t lead  = (uint8_t)(0xFFu >> ((x0 & last) * bpp)), trail = (uint8_t)(0xFF00u >> (((x1 & last) + 1) * bpp));
  int32_t b = (int32_t)(x0 >> ps), e = (int32_t)(x1 >> ps);

  if (b == e)
  {
    uint8_t* const at = row + ((b & pl) << 16) + (b >> pl);
    *at               = (uint8_t)((*at & ~(lead & trail)) | (fill & lead & trail));
    return;
  }
  if (lead != 0xFF)
  {
    uint8_t* const at = row + ((b & pl) << 16) + (b >> pl);
    *at               = (uint8_t)((*at & ~lead) | (fill & lead));
    ++b;
  }
  if (trail != 0xFF)
  {
    uint8_t* const at = row + ((e & pl) << 16) + (e >> pl);
    *at               = (uint8_t)((*at & ~trail) | (fill & trail));
    --e;
  }
  if (b > e) return;

  if (!pl)
  {
    fillRun(row + b, fill, (uint32_t)(e - b + 1));
    return;
  }
  const int32_t even = (b + 1) >> 1, odd = b >> 1;
  if (even <= (e >> 1)) fillRun(row + even, fill, (uint32_t)((e >> 1) - even + 1));
  if (e && odd <= ((e - 1) >> 1)) fillRun(row + 0x10000 + odd, fill, (uint32_t)(((e - 1) >> 1) - odd + 1));
}

static void PICO9918_IN_FLASH_FUNC(fillPolygons)(PICO9918_INST_ARG uint32_t p)
{
  const uint8_t* const v = tms9918->vram.bytes;
  const uint32_t sx = (uint16_t)GPU_WORD(p + 4), sy = (uint16_t)GPU_WORD(p + 6), fl = (uint16_t)GPU_WORD(p + 8);
  const int32_t yoff = GPU_WORD(p + 10);
  const uint8_t logop = (uint8_t)GPU_WORD(p + 20);
  int32_t box[4];
  readBox(v, p + 12, box);
  uint32_t poly = (uint16_t)GPU_WORD(p + 2);
  GPU_COST(COST_FILL, 1);

  gpu_draw_t g = {0};
  if (!drawContext(PICO9918_INST & g, logop, 0)) return;

  for (uint32_t n = (uint16_t)GPU_WORD(p); n; --n)
  {
    const uint32_t head = (uint16_t)GPU_WORD(poly), count = head & 0x0F, pts = poly + 4;
    const bool shown    = !fl || v[(fl + (uint16_t)GPU_WORD(poly + 2)) & 0xFFFF];
    poly += 4 + 2 * count;

    if (!shown || count < 3) continue;
    const uint8_t full = (uint8_t)((head >> 12) | (head & 0xF0));
    g.c.color          = full & g.c.cmask;
    uint8_t fill = fillByte(&g.c), odd = fill;

    /* A 4-bit polygon with a high nibble is a checkerboard of its two nibbles */
    if (g.c.pshift == 1 && (full >> 4))
    {
      fill = (uint8_t)((full << 4) | (full >> 4));
      odd  = full;
    }

    struct
    {
      int32_t x;
      int16_t ya;
      uint16_t d, q, rem, r;
      int8_t s;
    } edge[15];
    int32_t top = 32767, bottom = -32768;
    bool behind = false;
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t oa = (uint16_t)GPU_WORD(pts + 2 * i), ob = (uint16_t)GPU_WORD(pts + ((i + 1 == count) ? 0 : 2 * i + 2));
      int32_t xa = GPU_WORD(sx + oa), ya = GPU_WORD(sy + oa), xb = GPU_WORD(sx + ob), yb = GPU_WORD(sy + ob);
      behind |= xa == GPU_BEHIND;
      top    = (ya < top) ? ya : top;
      bottom = (ya > bottom) ? ya : bottom;
      if (ya > yb)
      {
        const int32_t tx = xa, ty = ya;
        xa = xb;
        ya = yb;
        xb = tx;
        yb = ty;
      }
      edge[i].x  = xa;
      edge[i].ya = (int16_t)ya;
      edge[i].d  = (uint16_t)(yb - ya);
      edge[i].s  = (xb < xa) ? -1 : 1;
      edge[i].q  = (uint16_t)((xb < xa) ? xa - xb : xb - xa);
    }
    if (behind) continue;
    top    = (top < box[1]) ? box[1] : top;
    bottom = (bottom > box[3]) ? box[3] : bottom;
    GPU_COST(COST_POLY, 1);
    GPU_COST(COST_ROW, (bottom >= top) ? bottom - top + 1 : 0);

    for (uint32_t i = 0; i < count; ++i)
    {
      const uint32_t d = edge[i].d, ad = edge[i].q, from = (uint32_t)((top > edge[i].ya) ? top - edge[i].ya : 0);
      if (!d)
      {
        edge[i].x = (edge[i].s < 0) ? edge[i].x - (int32_t)ad : edge[i].x;
        continue;
      }
      if (from > d) continue;
      edge[i].x += edge[i].s * (int32_t)(ad * from / d);
      edge[i].r   = (uint16_t)(ad * from % d);
      edge[i].q   = (uint16_t)(ad / d);
      edge[i].rem = (uint16_t)(ad % d);
    }

    for (int32_t y = top; y <= bottom; ++y)
    {
      int32_t left = 32767, right = -32768;
      for (uint32_t i = 0; i < count; ++i)
      {
        const uint32_t d = edge[i].d;
        if (y < edge[i].ya || (uint32_t)(y - edge[i].ya) > d) continue;
        const int32_t xl = edge[i].x, xr = d ? xl : xl + edge[i].q;
        left  = (xl < left) ? xl : left;
        right = (xr > right) ? xr : right;
        if (!d) continue;

        /* TRAP: a quotient and remainder step, so every row is exactly xa + dx * (y - ya) / dy with no divide */
        const uint32_t r = edge[i].r + edge[i].rem;
        edge[i].x += edge[i].s * (int32_t)(edge[i].q + (r >= d));
        edge[i].r = (uint16_t)((r >= d) ? r - d : r);
      }
      left  = (left < box[0]) ? box[0] : left;
      left  = (left < 0) ? 0 : left;
      right = (right > box[2]) ? box[2] : right;
      if (left <= right)
      {
        GPU_COST(COST_BYTE, (uint32_t)(right - left + 1) >> g.c.pshift);
        span(PICO9918_INST & g, ((y + yoff) & 1) ? odd : fill, (uint32_t)left, (uint32_t)right, (uint32_t)(y + yoff));
      }
    }
  }
}

static void PICO9918_IN_FLASH_FUNC(plotPoints)(PICO9918_INST_ARG uint32_t p)
{
  const uint8_t* const v = tms9918->vram.bytes;
  const uint32_t sx = (uint16_t)GPU_WORD(p + 2), sy = (uint16_t)GPU_WORD(p + 4), cols = (uint16_t)GPU_WORD(p + 6);
  const int32_t yoff = GPU_WORD(p + 10);
  int32_t box[4];
  readBox(v, p + 12, box);
  GPU_COST(COST_POINTS, 1);
  GPU_COST(COST_PLOT, (uint16_t)GPU_WORD(p));

  gpu_draw_t g = {0};
  if (!drawContext(PICO9918_INST & g, (uint8_t)GPU_WORD(p + 20), (uint8_t)GPU_WORD(p + 8))) return;
  const uint8_t colour = g.c.color;

  for (uint32_t n = (uint16_t)GPU_WORD(p), i = 0; i < n; ++i)
  {
    const int32_t x = GPU_WORD(sx + 2 * i), y = GPU_WORD(sy + 2 * i);
    if (x == GPU_BEHIND || x < box[0] || x > box[2] || y < box[1] || y > box[3]) continue;
    gpuPset(PICO9918_INST & g, (uint32_t)x, (uint32_t)(y + yoff),
            cols ? (uint8_t)(v[(cols + i) & 0xFFFF] & g.c.cmask) : colour);
  }
}

/** \brief the block's ENDS line or HMMV on the F18A bitmap layer; anything else draws nothing */
static void PICO9918_IN_FLASH_FUNC(layerCommand)(PICO9918_INST_ARG const uint8_t* r, uint8_t value)
{
  int32_t w[6];
  for (uint32_t i = 0; i < 6; ++i) w[i] = (int16_t)((r[2 * i] << 8) | r[2 * i + 1]);
  const uint8_t op = value >> 4, arg = r[13];

  gpu_draw_t g = {0};
  if (op == GPU_OP_ENDS && drawContext(PICO9918_INST & g, value, 0))
  {
    GPU_COST(COST_LINE, 1);
    drawLine(PICO9918_INST & g, w, r[12]);
  }
  else if (op == OP_HMMV && drawContext(PICO9918_INST & g, 0, r[12]))
  {
    const uint32_t nx = (uint16_t)w[4], ny = (uint16_t)w[5];
    const uint32_t x0 = (uint32_t)((arg & ARG_DIX) ? w[2] - (int32_t)nx + 1 : w[2]);
    GPU_COST(COST_HMMV, 1);
    GPU_COST(COST_HMMV_ROW, ny);
    GPU_COST(COST_HMMV_BYTE, (nx >> g.c.pshift) * ny);
    for (uint32_t k = 0; nx && k < ny; ++k)
    {
      span(PICO9918_INST & g, fillByte(&g.c), x0, x0 + nx - 1, (uint32_t)((arg & ARG_DIY) ? w[3] - (int32_t)k : w[3] + (int32_t)k));
    }
  }
}

/** \brief a GPU function at the parameters \p p; false for anything else */
static bool PICO9918_IN_FLASH_FUNC(gpuFunction)(PICO9918_INST_ARG uint32_t p, uint8_t value)
{
  if (value == GPU_EXT_PROJECT)
    projectPoints(PICO9918_INST p);
  else if (value == GPU_EXT_FACES)
    faceFlags(PICO9918_INST p);
  else if (value == GPU_EXT_FILL)
    fillPolygons(PICO9918_INST p);
  else if (value == GPU_EXT_POINTS)
    plotPoints(PICO9918_INST p);
  else if ((value >> 4) == GPU_OP_TRANSFORM)
    transformPoints(PICO9918_INST p);
  else if ((value >> 4) == GPU_OP_EDGES)
    drawEdges(PICO9918_INST p, value);
  else
    return false;
  return true;
}

static void PICO9918_IN_FLASH_FUNC(chain)(PICO9918_INST_ARG uint32_t p)
{
  const uint8_t* const v = tms9918->vram.bytes;
  for (uint32_t n = 256; n && GPU_WORD(p); --n, p += 4)
  {
    gpuFunction(PICO9918_INST (uint16_t)GPU_WORD(p + 2), (uint8_t)GPU_WORD(p));
  }
}

/** \brief SX to NY between the GPU's word order and the V9938's register order */
static void PICO9918_IN_FLASH_FUNC(swapBlockWords)(uint8_t* r)
{
  for (uint32_t i = 0; i < REG_CLR - REG_SX; i += 2)
  {
    const uint8_t b = r[i];
    r[i]            = r[i + 1];
    r[i + 1]        = b;
  }
}

/**
 * \brief the GPU wrote the trigger in the hybrid: run the block's command to the end, at once
 *
 * Its own context, so a host command in flight, a transfer included, is only paused and no
 * host-visible status changes. The transfers need the host, so the GPU cannot run them.
 */
void PICO9918_IN_FLASH_FUNC(pico9918_v9938_cmd_gpu)(PICO9918_INST_ONLY_ARG)
{
  uint8_t* const ports = PICO9918_DMA_PORTS(tms9918);
  uint8_t* const r     = ports + (PICO9918_MAP_V9938_CMD_BLOCK - 0x8000);
  const uint8_t value  = ports[PICO9918_MAP_V9938_CMD_TRIGGER - 0x8000];
  const uint32_t p     = (uint32_t)((r[0] << 8) | r[1]);

  ports[PICO9918_MAP_V9938_CMD_TRIGGER - 0x8000] = 0;
  const bool layer = PICO9918_UNLOCKED(tms9918);
  if (!(layer || (tms9918->v9938Hybrid && PICO9918_V9938_ACTIVE(tms9918))) || IS_TRANSFER(value >> 4)) return;

#if !PICO9918_GPU_BUDGETED
  const uint32_t start = PICO9918_HOST_TIME_US();
#endif
  GPU_COST(COST_CALL, 1);
  if (value == GPU_EXT_INFO)
  {
    r[0] = 0x99;
    r[1] = 0x38;
    r[2] = 0;
    r[3] = GPU_API_VERSION;
    r[4] = 0;
    r[5] = (1u << GPU_EXT_INFO) | (1u << GPU_EXT_PROJECT) | (1u << GPU_EXT_FACES) | (1u << GPU_EXT_FILL) |
           (1u << GPU_EXT_CHAIN) | (1u << GPU_EXT_POINTS);
  }
  else if (value == GPU_EXT_CHAIN)
  {
    chain(PICO9918_INST p);
  }
  else if (!gpuFunction(PICO9918_INST p, value))
  {
    if (layer)
    {
      layerCommand(PICO9918_INST r, value);
    }
    else
    {
      swapBlockWords(r);
      blockCommand(PICO9918_INST r, value);
      swapBlockWords(r);
    }
  }
#if !PICO9918_GPU_BUDGETED
  tms9918->v9938.gpuCmdUs += PICO9918_HOST_TIME_US() - start;
#endif
}

/** \brief run the block's command \p value to the end, at once */
static void PICO9918_IN_FLASH_FUNC(blockCommand)(PICO9918_INST_ARG uint8_t* r, uint8_t value)
{
  if ((value >> 4) == GPU_OP_ENDS) endsToLine(r, &value);

  gpu_draw_t g = {0};
  g.c.color                          = r[REG_CLR - REG_SX];
  r[PICO9918_V9938_REG_CMD - REG_SX] = value;

  start(PICO9918_INST &g.c, value);
  if (g.c.op == OP_HMMV && !(g.c.arg & ARG_MXD))
  {
    hmmvRows(PICO9918_INST & g.c);
  }
  else if (g.c.op == OP_LINE && !(g.c.arg & ARG_MXD))
  {
    GPU_COST(COST_LINE, 1);
    lineDots(PICO9918_INST & g);
  }
  else
  {
    GPU_COST(COST_UNITS, 1);
    while (g.c.op && unit(PICO9918_INST & g.c))
    {
      GPU_COST(COST_UNIT, 1);
    }
  }
  if (g.c.op) finish(PICO9918_INST & g.c);

  r[15] = g.c.status;
  r[16] = g.c.color;
  r[17] = (uint8_t)(g.c.borderX >> 8);
  r[18] = (uint8_t)g.c.borderX;
}

/* TRAP: stays in RAM - a firmware update erases flash while core 0 keeps stepping, so idle must not reach cmdRun */
PICO9918_DLLEXPORT
bool pico9918_cmd_step(PICO9918_INST_ARG uint32_t budget)
{
  pico9918_v9938_cmd_t* const c = &tms9918->v9938.cmd;

  /* idle time banks no credit */
  if (!c->op)
  {
    c->spent = c->produced;
    return false;
  }
  return cmdRun(PICO9918_INST c, budget);
}

#endif
