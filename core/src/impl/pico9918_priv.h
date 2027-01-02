/**
 * \file
 * \brief pico9918-core - the private instance layout
 *
 * Copyright (c) 2021 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * The instance struct, the register and status accessors, and the privileged inline
 * surface: everything a host needs that a plain consumer must not reach for. An
 * emulator includes pico9918.h and its platform header; a host that drives the chip
 * from an interrupt includes this, and takes on the ordering rules each entry states.
 *
 * The Impl entries are inline rather than calls because their callers are the host bus
 * handlers and the per-scanline path, where a `bl` is not free.
 *
 * A DEBUGGER IS THE SECOND AUDIENCE, and the rule for it is which surface, not which
 * operation.
 *
 * Reads are public because reads are safe, and the published set is meant to be
 * complete. pico9918.h has the chip - pico9918_peek_status, pico9918_status_value,
 * pico9918_read_data_no_inc, pico9918_reg_value, pico9918_vram_value - and gpu/gpu.h
 * has the GPU: pico9918_gpu_pc, pico9918_gpu_mem_value, pico9918_gpu_mem_size,
 * pico9918_gpu_reg_value, pico9918_gpu_status. A bridge that finds itself in this
 * header for a READ has taken a wrong turn rather than made a judgement call, and if
 * something genuinely has no public read then the gap is the bug.
 *
 * pico9918_debug.h is the rest of that set where a build asks for it - the span read and
 * write, the map itself, the register file's own byte, and the register STORE that used
 * to be the crossing described below.
 *
 * Two of those pairs look alike and are not:
 *
 *   pico9918_vram_value    | the guest's view, so it stops at 0x3FFF
 *   pico9918_gpu_mem_value | the BACKING STATE, not the map a GPU program observes: it
 *                          | reaches GRAM, the palette, and the register and status
 *                          | windows, each byte exactly once,
 *                          | where a running personality mirrors four windows across
 *                          | 4KB and answers 0 in the holes
 *   pico9918_reg_value     | VR0-VR63, and the guest's view of them: on a locked device
 *                          | it decodes three address bits, so reg 30 reads R6. The
 *                          | physical register behind that is TMS_REGISTER, below
 *   pico9918_gpu_reg_value | the GPU's own R0-R15, out of its register file
 *
 * WRITES that must not behave like the guest were the reason to be here, and the one
 * that mattered has since been published. Every public register write but that one goes
 * through the bus and so takes the unlock gate and the locked-mask aliasing with it - a
 * locked device redirects VR30 to R6 rather than refusing it. A register editor writing
 * what the operator typed wants pico9918_debug_reg_write, which is `TMS_REGISTER(tms9918,
 * reg) = value` plus the four things a store still owes the instance.
 *
 * And the invariant that removal established: a PUBLIC entry must not silently write
 * somewhere other than where its parameter names. The engine below takes the raw select
 * byte, `0x80 | reg`, and is here rather than published for exactly that reason - typed
 * as a register enum it turned PICO9918_REG_UNLOCK into a write of R1. Anything moved
 * out to the public surface has to be honest about its own argument first.
 *
 * Nothing here is stable. It is versioned with the library and moves when the library
 * does, so a tool that reaches in is pinned to a commit. That is the trade, and it is
 * why anything on the guest's normal path belongs on the public surface instead.
 */

#pragma once

#include "platform.h"

#ifdef PICO_BUILD
#include "pico/stdlib.h"
#endif

#include "../pico9918.h"
#include "../pico9918_config.h"
#include "pico9918_v9938_priv.h"
#include "pico9918_sms_priv.h"


#define GRAPHICS_NUM_COLS   32
#define GRAPHICS_NUM_ROWS   24
#define GRAPHICS_CHAR_WIDTH 8

#define TEXT_NUM_COLS   40
#define TEXT_NUM_ROWS   24
#define TEXT_CHAR_WIDTH 6
#define TEXT_PADDING_PX 8
#define TEXT80_NUM_COLS 80

/* 80 columns at eight bits a pixel. It buys the tile palette select, ECM, the bitmap layer and
   the shared composite in 80-column text, none of which a four-bit line can represent at all.
   This is the scanline buffer's width, so it is settled at build time, and it is what decides
   whether PICO9918_CHIP_PICO9918_PRO is a personality this build can be at all. The host default
   is wide; firmware selects it from the board. The tier then chooses within that - see
   PICO9918_WIDE_T80. */
#ifndef PICO9918_TEXT80_8BPP
#define PICO9918_TEXT80_8BPP PICO9918_BUILD_TEXT80_8BPP
#elif (PICO9918_TEXT80_8BPP != 0) != (PICO9918_BUILD_TEXT80_8BPP != 0)
#error "PICO9918_TEXT80_8BPP disagrees with the archive - drop it and let pico9918_build_config.h supply it"
#endif

/* The widest line any mode on this build renders. 80 columns show 480 pixels inside a 512-pixel
   line, which is 256 bytes at four bits a pixel and 512 at eight. */
#if PICO9918_TEXT80_8BPP
#define SCANLINE_BYTES_MAX (TMS9918_PIXELS_X * 2)
/* the picture begins at sprite pixel 8 in either depth, so its byte offset doubles with the depth
   while the sprite grid it is measured in does not */
#define TEXT80_PADDING_PX (TEXT_PADDING_PX * 2)
#else
#define SCANLINE_BYTES_MAX TMS9918_PIXELS_X
#define TEXT80_PADDING_PX  TEXT_PADDING_PX
#endif

/* room for the cell a fine scroll uncovers past the picture's far edge */
#define SCANLINE_BUFFER_BYTES (SCANLINE_BYTES_MAX + 8)
#define SCANLINE_MASK_WORDS   ((SCANLINE_BUFFER_BYTES + 31) / 32)

#define PATTERN_BYTES         8
#define GFXI_COLOR_GROUP_SIZE 8

#define MAX_SPRITES 32

#define SPRITE_ATTR_Y        0
#define SPRITE_ATTR_X        1
#define SPRITE_ATTR_NAME     2
#define SPRITE_ATTR_COLOR    3
#define SPRITE_ATTR_BYTES    4
#define LAST_SPRITE_YPOS     0xD0
#define MAX_SCANLINE_SPRITES 4

#define BASE_VRAM_SIZE (1 << 14) /* 16kB */
#define VRAM_SIZE      (1 << 16) /* 64kB */

/* Enhanced registers are read outside the unlock gate - the backdrop's R24, the frame
   module's R19 - so the mapped register file keeps the full F18A width. */
#define TMS_REGISTERS        64
#define TMS_STATUS_REGISTERS 16

#define VRAM_MASK (BASE_VRAM_SIZE - 1) /* 0x3fff */

/* CPU-side VRAM mask. TODO: base-dependent, for 16K TMS9918A/F18A mirroring
   against the V9938's 128K */
#define PICO9918_CPU_VRAM_MASK(tms) VRAM_MASK

/* R1 bit 7 is the 4K/16K DRAM select, and only a part that drives DRAM has one. A
   fixed PICO9918 build has SRAM, so the transform folds away entirely there. */
#if PICO9918_BUILD_RUNTIME_CHIP
#define PICO9918_VRAM_4K_CHIP(T) PICO9918_HAS(T, PICO9918_FEAT_VRAM_4K)
#else
#define PICO9918_VRAM_4K_CHIP(T) false
#endif


typedef struct
{
  uint8_t base[BASE_VRAM_SIZE]; // 0x0000-0x3FFF (16KB)
  /* video ram */
  uint8_t gram1[0x1000]; // 0x4000-0x4fff (4KB) 2x repeated 2KB
  uint16_t pram[0x0800]; // 0x5000-0x5fff (4KB) 32x repeated 128B

  /* 64 write-only registers */
  uint8_t registers[TMS_REGISTERS]; // 0x6000-0x6040

  uint8_t gram2[0x1000 - TMS_REGISTERS]; // 0x6040-0x6FFF (~4KB)
  uint8_t scanline;                      // 0x7000
  uint8_t blanking;                      // 0x7001
  uint8_t gram3[0x4000 - 2];             // 0x7002-0xAFFF (~16KB)

  /* status registers (read-only) */
  uint8_t status[TMS_STATUS_REGISTERS]; // 0xB000

  uint8_t gram4[0x5000 - TMS_STATUS_REGISTERS]; // 0xB010-0xFFFF (~20KB)
} pico9918_mem_map_t;

#if PICO9918_V9938_BASE
#if PICO_RP2040
#define PICO9918_EXP_RAM 0
#else
#define PICO9918_EXP_RAM 1
#endif
#define PICO9918_VRAM_BYTES (0x20000 + PICO9918_EXP_RAM * 0x10000)
#define PICO9918_GPU_PAGE_BYTES 256
#define PICO9918_GPU_PAGES (0x10000 / PICO9918_GPU_PAGE_BYTES)
#define PICO9918_PRAM_ENTRIES 64
#define PICO9918_DMA_BYTES 32

/* The F18A state, out of guest VRAM. 256-byte aligned by following it. Each piece owns a
   256-byte slot that is the whole of one GPU page, so the rest of the slot is GPU RAM:
     0x000 pram       128  GPU 0x5000  guard 1
     0x100 dma         32  GPU 0x8000  guard 0
     0x200 registers   64  GPU 0x6000
     0x300 status      16  GPU 0xB000
     0x400 scanline, blanking, then the sink for the F18A personality's absent pages  GPU 0x7000 */
typedef struct
{
  uint16_t pram[PICO9918_PRAM_ENTRIES];
  uint8_t pramRam[PICO9918_GPU_PAGE_BYTES - PICO9918_PRAM_ENTRIES * sizeof(uint16_t)];
  uint8_t dma[PICO9918_DMA_BYTES];
  uint8_t dmaRam[PICO9918_GPU_PAGE_BYTES - PICO9918_DMA_BYTES];
  uint8_t registers[TMS_REGISTERS];
  uint8_t registersRam[PICO9918_GPU_PAGE_BYTES - TMS_REGISTERS];
  uint8_t status[TMS_STATUS_REGISTERS];
  uint8_t statusRam[PICO9918_GPU_PAGE_BYTES - TMS_STATUS_REGISTERS];
  uint8_t scanline;
  uint8_t blanking;
  uint8_t sink[PICO9918_GPU_PAGE_BYTES - 2 * sizeof(uint8_t)];
} pico9918_live_t;

#define PICO9918_GPU_MEM_BYTES 0x10000u
#endif

/* Whether a GPU pass can be capped, and so whether the library can pace one itself. The
   hand-written Thumb cores run a program to completion and ignore a cap; the builds that
   have them are boards, which run the GPU on a core of their own. Here rather than in
   gpu.c because the scanline path has to fold the pacing away, not test for it. */
#if defined(PICO_BUILD) && !defined(PICO9918_GPU_C_CORE)
#define PICO9918_GPU_BUDGETED 0
#else
#define PICO9918_GPU_BUDGETED 1
#endif

/* R0-R15 as big-endian words. A board is single-instance, so they take scratch RAM there */
#define PICO9918_GPU_REG_BYTES 32
#ifdef PICO_BUILD
extern uint8_t pico9918_gpu_regs[PICO9918_GPU_REG_BYTES];
#define PICO9918_GPU_REGS(T) (pico9918_gpu_regs)
#else
#define PICO9918_GPU_REGS(T) ((T)->gpuRegs)
#endif

/* Has the F18A been unlocked, and is this a write to the register that decides it? The
   runtime personality gate decides whether the write is honoured. */
#define PICO9918_UNLOCKED(T)     ((T)->isUnlocked)
#define PICO9918_UNLOCK_REG(R)   ((R) == (0x80 | PICO9918_REG_UNLOCK))
#define PICO9918_UNLOCK_VALUE(V) (((V) & 0xfc) == PICO9918_R57_UNLOCK)

/* What a personality answers to. Derived once, in pico9918_set_chip, so each site reads
   one bit rather than re-deriving the ladder. Only what a personality can be asked to do
   differently is a bit: the GPU is not one, because a program can only be started
   through registers the unlock gate already covers.

   Without the runtime switch there is nothing to gate - the build is one chip, and what
   that chip can do it already does - so every one of them folds to a literal true and
   the gates cost a board exactly what they cost it before they existed. */
#define PICO9918_FEAT_UNLOCK  0x01 /* the F18A unlock write is honoured */
#define PICO9918_FEAT_CONFIG  0x02 /* the VR58/59 config port and R63 firmware update */
#define PICO9918_FEAT_OVERLAY 0x04 /* the splash and diagnostics overlays */
#define PICO9918_FEAT_BITMAP  0x08 /* R0 M3 is decoded, so Graphics II exists */
#define PICO9918_FEAT_VRAM_4K 0x10 /* R1 bit 7 is decoded, so 4K DRAM addressing exists */
#define PICO9918_FEAT_WIDE_T80 0x20 /* enhanced colour reaches 80-column text, which needs a byte a pixel */
#define PICO9918_FEAT_GPU_RAM  0x40 /* the GPU's whole 64KB is memory, not the F18A's windows */

#if PICO9918_BUILD_RUNTIME_CHIP
#define PICO9918_HAS(T, F) (((T)->features & (F)) != 0)
/* SR1 is what software probing for an F18A reads: 0xE0 is the F18A ID, and the PICO9918
   sets 0x08 for anyone who cares that it is not a real one. The base personality shares
   the F18A value and never shows it: reaching SR1 needs a write to R15, which is above
   the eight a locked device admits.

   TRAP: >=, not ==. A PRO is a PICO9918 to software probing for one, so every
   personality at or above PICO9918 answers 0xE8 and a tier added above must not fall
   through to the real-F18A value by being numbered past the test. */
#define PICO9918_SR1_ID(T) (((T)->chip >= PICO9918_CHIP_PICO9918) ? 0xE8 : 0xE0)
#else
#define PICO9918_HAS(T, F) true
#define PICO9918_SR1_ID(T) 0xE8
#endif

#if PICO9918_V9938_BASE
#define PICO9918_REGISTERS(T) ((T)->live.registers)
#define TMS_STATUS(T, R)      (T->live.status[R])
#define PICO9918_PRAM_FIELD   live.pram
#define PICO9918_SCANLINE(T)  ((T)->live.scanline)
#define PICO9918_BLANKING(T)  ((T)->live.blanking)
#define PICO9918_DMA_PORTS(T) ((T)->live.dma)
#else
#define PICO9918_REGISTERS(T) ((T)->vram.map.registers)
#define TMS_STATUS(T, R)      (T->vram.map.status[R])
#define PICO9918_PRAM_FIELD   vram.map.pram
#define PICO9918_SCANLINE(T)  ((T)->vram.map.scanline)
#define PICO9918_BLANKING(T)  ((T)->vram.map.blanking)
#define PICO9918_DMA_PORTS(T) (&(T)->vram.bytes[0x8000])
#endif
#define PICO9918_PRAM(T) ((T)->PICO9918_PRAM_FIELD)

/* TRAP: Thumb-1 reaches 31 bytes past a base, and from the instance pointer the registers and
   the bus state are 128KB away, so each access costs its own literal. These two pointers put a
   base beside each. PICO9918_BUS is the same instance addressed from its bus state: a function
   that uses it must take everything from it, or it pays for both pointers. */
#if PICO9918_SINGLE_INSTANCE && PICO9918_BASE_POINTERS
extern uint8_t* const pico9918_regs_base;
extern uint8_t* const pico9918_bus_base;
#define TMS_REGISTER(T, R) (pico9918_regs_base[R])
#define PICO9918_BUS(T)    ((pico9918_t*)(pico9918_bus_base - offsetof(pico9918_t, currentAddress)))
#else
#define TMS_REGISTER(T, R) (PICO9918_REGISTERS(T)[R])
#define PICO9918_BUS(T)    (T)
#endif

/* Graphics II is the A in TMS9918A: the pre-A personality does not decode R0 M3.
   PICO9918_HAS folds to a literal true without the runtime switch. */
#define PICO9918_GM2(T) PICO9918_HAS(T, PICO9918_FEAT_BITMAP)

/* The PRO tier's wide 80-column line. Only asked where the build has the buffer for it,
   so a narrow build never reaches this and a board folds it to a literal true. */
#define PICO9918_WIDE_T80(T) PICO9918_HAS(T, PICO9918_FEAT_WIDE_T80)

/* An F18A's GPU reaches a few small windows above 16KB and mirrors each across its 4KB;
   a PICO9918 backs the whole address space with RAM, which is what the assembly cores do. */
#define PICO9918_GPU_FLAT_MEM(T) PICO9918_HAS(T, PICO9918_FEAT_GPU_RAM)

/* A TMS9918A does not decode R0 bit 2. */
#define PICO9918_CAN_UNLOCK(T) PICO9918_HAS(T, PICO9918_FEAT_UNLOCK)
#define PICO9918_M4(T)                                                                             \
  (PICO9918_CAN_UNLOCK(T) && (TMS_REGISTER(T, TMS_REG_0) & TMS_R0_MODE_TEXT_80))

#if PICO9918_BUILD_LAYER_MASK
#define PICO9918_DRAWS(T, BIT)             (((T)->suppress & (BIT)) == 0)
#define PICO9918_SUPPRESSED(T, BIT)        (((T)->suppress & (BIT)) != 0)
#define PICO9918_LAYER_SUB(T, BIT, SUB, V) (((T)->suppress & (BIT)) ? (uint32_t)(SUB) : (uint32_t)(V))
#else
#define PICO9918_DRAWS(T, BIT)             1
#define PICO9918_SUPPRESSED(T, BIT)        0
#define PICO9918_LAYER_SUB(T, BIT, SUB, V) ((uint32_t)(V))
#endif


/* PRIVATE DATA STRUCTURE
  * ---------------------- */
struct pico9918_s
{
  /* First: every VRAM, register and status access goes through this union, so at offset
     zero the instance pointer doubles as its base, and the GPU MPU guard's two ranges
     are page-aligned by construction rather than by an offset-derived mask. */
#if PICO9918_V9938_BASE
  struct
  {
    uint8_t bytes[PICO9918_VRAM_BYTES];
  } vram;
  pico9918_live_t live;
#else
  union
  {
    uint8_t bytes[VRAM_SIZE];
    pico9918_mem_map_t map;
  } vram;
#endif

  /* current address for cpu access (auto-increments) */
  uint32_t currentAddress;

  uint16_t gpuAddress;

  /* the last host command to the GPU, PICO9918_GPU_CMD_*. Written by the host bus side alone */
  volatile uint16_t gpuCommand;

#if PICO9918_GPU_BUDGETED
  /* The GPU's status register, across a bounded step and nothing else. run9900 keeps
     it in a local, which is all a run to completion needs; a budget can expire between
     the compare that sets a flag and the jump that reads it, so a resume that started
     from zero would take the wrong branch. Only the portable core takes a budget, so
     only the portable core reads this. */
  uint16_t gpuStatus;
#endif

  /* address or register write stage (0 or 1) */
  uint8_t regWriteStage;

  /* holds first stage of write to address/register port */
  uint8_t regWriteStage0Value;

  /* buffered value */
  uint8_t readAheadBuffer;

  uint8_t lockedMask;  // 0x07 when locked, 0x3F when unlocked
  uint8_t unlockCount; // number of unlock steps taken
  bool isUnlocked;     // boolean version of lockedMask - read through PICO9918_UNLOCKED

  volatile uint8_t restart;
  volatile uint8_t flash;

#if PICO9918_GPU_BUDGETED
  /* Zero leaves an armed program to whoever else runs it. See pico9918_gpu_set_clock. */
  uint32_t gpuIps;
  uint32_t gpuSlice;
#endif
#ifndef PICO_BUILD
  uint8_t gpuRegs[PICO9918_GPU_REG_BYTES];
#endif

  /* palette writes are done in two stages too */
  uint8_t palWriteStage;
  uint8_t palWriteStage0Value;
  uint8_t palDirty;

  /* runtime base VDP selection (independent of F18A unlock) */
  uint8_t vdpBase; /* PICO9918_BASE_* */
#if PICO9918_V9938_BASE || PICO9918_SMS_BASE
  uint8_t activeBase; /* vdpBase while the F18A is locked, else PICO9918_BASE_TMS9918 */
#endif

#if PICO9918_V9938_BASE
  pico9918_v9938_t v9938; /**< the V9938 base's own state */
#if PICO9918_GPU_BUDGETED
  uintptr_t gpuDelta[PICO9918_GPU_PAGES]; /**< per 256-byte GPU page, host address minus GPU address */
  uint64_t gpuCmdDebt;    /**< a board's time for the GPU's own commands, in 1/16 ns, not yet paid in instructions */
  uint64_t gpuCmdCharged; /**< all of that time, paid or not, for CMD% */
#endif
#endif

#if PICO9918_SMS_BASE
  pico9918_sms_t sms; /**< the SMS base's own state */
#endif

#if PICO9918_BUILD_RUNTIME_CHIP
  /* which chip this instance answers as, and the same thing as the bit per feature the
     gates read. Both survive a reset - see pico9918_set_chip. Absent from a board's
     build, which is one chip and gates nothing. */
  uint8_t chip;     /* pico9918_chip_t */
  uint8_t features; /* PICO9918_FEAT_* - read through PICO9918_HAS */
#endif

  bool scanlineHasSprites;
#if PICO9918_V9938_BASE
  uint8_t v9938HybridKey; /* R#57 steps towards the hybrid: the key, then each unlock value */
  uint8_t v9938Hybrid;    /* the GPU runs beside the V9938, which stays the base's personality */
#endif

#if PICO9918_BUILD_LAYER_MASK
  uint32_t suppress; /* PICO9918_SUPPRESS_* - read through PICO9918_DRAWS */
#endif

#if PICO9918_BUILD_STEP_CALLBACK
  /* Survives a reset - a guest resetting the VDP must not disarm the debugger. */
  pico9918_gpu_step_fn stepFn;
  void* stepUserdata;
#endif

  uint32_t counterBase; /* the origin while counterRunning, else the held count */
  bool counterRunning;

  struct
  {
    uint16_t y;      /* raw scanline */
    uint16_t y1;     /* T1 layer Y after scroll (= y when locked or scroll=0) */
    uint16_t y2;     /* T2 layer Y after scroll (= y when T2 disabled or locked) */
    bool swapY1Page; /* T1 name-table page swap flag */
    bool swapY2Page; /* T2 name-table page swap flag */
    uint8_t* pixels; /* pointer to caller-owned output pixel buffer */
  } scanCtx;

  uint8_t config[256];
  bool configDirty;

  /* the VDP state the configuration seeds - palette, sprite limit, scanlines - is
     owed. Not palDirty above, which is the converted palette copy owing PRAM. */
  bool configVdpDirty;

  /* TRAP: 8-byte aligned, or the row emitters compile larger and slower. One extra tile for scroll. */
  uint8_t __aligned(8) tileLayer2Buffer[SCANLINE_BUFFER_BYTES];
  uint8_t __aligned(8) tileLayer1Buffer[SCANLINE_BUFFER_BYTES];
  uint32_t __aligned(8) layerSelectionMask[SCANLINE_MASK_WORDS]; // 1 bit per pixel: 0=T1, 1=T2
  uint32_t __aligned(4) finalMask[SCANLINE_MASK_WORDS];          // 1 bit per pixel: 0=T1, 1=T2

  /* Frame interrupt / status state. Not volatile, and touched from both the CPU-interface
     handlers and the frame path; the critical section around updateInterrupts is what
     orders them. */
  bool frameInt;       /* current /INT pin state (true = asserted) */
  uint8_t frameStatus; /* SR0 shadow - the latch the frame path merges into */
  bool frameDoneInt;   /* interrupt already raised this frame? */

#if !PICO9918_SINGLE_INSTANCE
  /* The integration layer's host callbacks, per instance. Absent from the single-instance
     struct entirely: that build keeps them in file statics, so a board's layout is what it
     was and the MPU guard's offset assertion above still holds. */
  struct
  {
    pico9918_config_applied_fn fn;
    void* userdata;
  } configApplied;

  struct
  {
    pico9918_config_reload_fn fn;
    void* userdata;
  } configReload;

  struct
  {
    pico9918_gpu_flash_fn fn;
    void* userdata;
  } gpuFlash;

  struct
  {
    pico9918_gpu_config_save_fn fn;
    void* userdata;
  } gpuConfigSave;

  struct
  {
    pico9918_interrupt_fn fn;
    void* userdata;
  } interrupt;
#endif
};

/* Every platform, because two things rest on it: the public PICO9918_MAP_* offsets are
   offsets from the instance pointer, and the MPU guard anchor (see guard() in gpu/gpu.c)
   derives its page-aligned windows from vram's address. Restore the layout, never shift
   either. */
_Static_assert(offsetof(struct pico9918_s, vram) == 0,
               "vram offset moved - PICO9918_MAP_* and the GPU MPU guard ranges both break");

static inline uint8_t pico9918_scan_sprite_limit(const pico9918_t* t)
{
  if (PICO9918_HAS(t, PICO9918_FEAT_CONFIG))
  {
    const uint8_t sprites = 4 << t->config[PICO9918_CONF_SCANLINE_SPRITES];
    return sprites < MAX_SPRITES ? sprites : MAX_SPRITES - 1;
  }
  return PICO9918_CAN_UNLOCK(t) ? MAX_SPRITES - 1 : MAX_SCANLINE_SPRITES;
}

#if PICO9918_SINGLE_INSTANCE
extern pico9918_t* const tms9918;
#endif

/* The line's own metadata (pico9918.c), on the impl surface because pico9918_frame.c reads all
 * of it every active line and each public accessor is a real `bl` across the TU boundary.
 *
 * Shared between instances, like the palette LUT: pico9918_scan_line sets the mode from the
 * instance's own registers on entry, and a mismatch there is what marks that LUT dirty.
 *
 * TRAP: this block must stay below the tms9918 declaration above. Placed before it, a
 * single-instance build fails on an identifier that has not been declared yet, and the error
 * names the inline body rather than the ordering.
 */
extern pico9918_mode_t pico9918_cached_mode;
extern const uint8_t* pico9918_cached_line_source;

/* Is this row 80 columns at one byte a pixel - twice as wide a line, on two pixel grids?
   Without the tier it is a literal false, so every count and shift below it folds away.
   Unlocked only, and that is not a restriction: all four things the tier buys are F18A features
   that need the unlock anyway, so locked 80-column text keeps the packed line and its own
   emitter. */
#if PICO9918_TEXT80_8BPP
#define TEXT80_WIDE_ROW \
  (pico9918_cached_mode == TMS_MODE_TEXT80 && PICO9918_UNLOCKED(tms9918) && PICO9918_WIDE_T80(tms9918))
#else
#define TEXT80_WIDE_ROW false
#endif

PICO9918_INLINE pico9918_mode_t pico9918_display_mode_impl(PICO9918_INST_ONLY_ARG)
{
  (void)tms9918;
  return pico9918_cached_mode;
}

PICO9918_INLINE uint32_t pico9918_line_bytes_impl(PICO9918_INST_ONLY_ARG)
{
  (void)tms9918;
  return TEXT80_WIDE_ROW ? SCANLINE_BYTES_MAX : TMS9918_PIXELS_X;
}

PICO9918_INLINE const uint8_t* pico9918_line_source_impl(PICO9918_INST_ONLY_ARG)
{
  (void)tms9918;
  return pico9918_cached_line_source;
}

/**
 * \brief where a CPU-side VRAM access lands
 *
 * A part that drives DRAM multiplexes the address as a row and a column, and R1 bit 7
 * says how wide each half is. At 16K it is seven bits of each and the address is used
 * raw. At 4K it is six of each, driven into the seven that the 16K DRAMs on the board
 * still want, which rotates the middle seven bits up one place and leaves the low six
 * and the top one where they were.
 *
 * Only the CPU side. Display fetches take the address the tables name, because an F18A
 * has no such bit at all and nothing drives a picture out of 4K on a 16K machine.
 */
PICO9918_INLINE_HOT uint32_t pico9918_cpu_vram_addr_impl(PICO9918_INST_ARG uint32_t addr)
{
  addr &= PICO9918_CPU_VRAM_MASK(tms9918);

  if (PICO9918_VRAM_4K_CHIP(tms9918) && !(TMS_REGISTER(tms9918, TMS_REG_1) & TMS_R1_RAM_16K))
  {
    /* static bits | shifted bits | rotated bit */
    addr = (addr & 0x203f) | ((addr & 0x0fc0) << 1) | ((addr & 0x1000) >> 6);
  }

  return addr;
}

/**
 * \brief set a register from the second byte of a host register write
 *
 * \p regSelect is that byte, not a register number: bit 7 set, the register in the low
 * six. The locked-mask aliasing and the M4 rule are both defined on it, which is why it
 * is not a pico9918_register_t. Carries the unlock sequence, the GPU arming writes, the
 * palette rebuild, and the /INT reconcile on the three writes that can change the pin -
 * R0, R1 and the unlock latch. Out of line, unlike its neighbours here: it is large, and
 * the inline entry below is its only hot caller.
 */
PICO9918_INTERNAL
void pico9918_write_reg_value_impl(PICO9918_INST_ARG uint8_t regSelect, uint8_t value);

/** \brief follow a change of the base or the lock into activeBase */
PICO9918_INLINE void pico9918_active_base_impl(PICO9918_INST_ONLY_ARG)
{
#if PICO9918_V9938_BASE || PICO9918_SMS_BASE
  tms9918->activeBase = PICO9918_UNLOCKED(tms9918) ? PICO9918_BASE_TMS9918 : tms9918->vdpBase;
#endif
}

#if PICO9918_SMS_BASE
/** \brief the SMS VDP answers: it is the base and the F18A is locked */
#define PICO9918_SMS_ACTIVE(T) ((T)->activeBase == PICO9918_BASE_SMS)

/** \brief a base other than the TMS9918A answers, which is the one test the TMS9918A path pays */
#define PICO9918_BASE_ACTIVE(T) ((T)->activeBase != PICO9918_BASE_TMS9918)

/** \brief a 4-bit mask as a word of byte masks, its top bit in byte 0 */
extern uint32_t __aligned(4) pico9918_nibble_mask[16];

void pico9918_sms_write_ctrl(PICO9918_INST_ARG uint8_t data);
void pico9918_sms_write_cram(PICO9918_INST_ARG uint8_t data);
void pico9918_sms_reset(PICO9918_INST_ONLY_ARG);
int pico9918_sms_lines(PICO9918_INST_ONLY_ARG);
void pico9918_sms_line_start(PICO9918_INST_ARG uint32_t line);
uint8_t pico9918_sms_scan_line(PICO9918_INST_ARG uint32_t y, uint8_t* pixels);
#endif

#if PICO9918_V9958_BASE
/** \brief \p B is the V9938 or the V9958 base */
#define PICO9918_V99X8_BASE(B) ((uint8_t)((B) - PICO9918_BASE_V9938) < 2)
/** \brief the active V9938 base has the V9958's additions */
#define PICO9918_V9958(T) ((T)->activeBase == PICO9918_BASE_V9958)
#else
#define PICO9918_V99X8_BASE(B) ((B) == PICO9918_BASE_V9938)
#define PICO9918_V9958(T)      0
#endif

#if PICO9918_V9938_BASE
/** \brief the V9938 or V9958 answers: it is the base and the F18A is locked */
#define PICO9918_V9938_ACTIVE(T) PICO9918_V99X8_BASE((T)->activeBase)
/** \brief ports 2 and 3 are the V9938's: MDE1 is wired, so the V9938 answers them */
#define PICO9918_V9938_PORTS(T) \
  (PICO9918_V9938_ACTIVE(T) && (T)->config[PICO9918_CONF_MDE1_MODE] == PICO9918_MDE1_ACTIVE_HIGH)
/** \brief interlace with even/odd pages, R#9 IL and EO both set */
#define PICO9918_V9938_IL_EO(T)  ((TMS_REGISTER(T, PICO9918_V9938_REG_MODE3) & 0x0C) == 0x0C)
/** \brief each line shows twice: the F18A's R#0 bit, or IL and EO on the V9938 */
#define PICO9918_DOUBLE_ROWS(T) \
  (PICO9918_V9938_ACTIVE(T) ? PICO9918_V9938_IL_EO(T) : (TMS_REGISTER(T, TMS_REG_0) & TMS_R0_DOUBLE_ROWS) != 0)

void pico9918_v9938_write_ctrl(PICO9918_INST_ARG uint8_t data);
uint8_t pico9918_v9938_fetch(PICO9918_INST_ONLY_ARG);
void pico9918_v9938_write_palette(PICO9918_INST_ARG uint8_t data);
void pico9918_v9938_write_indirect(PICO9918_INST_ARG uint8_t data);
void pico9918_v9938_write_reg(PICO9918_INST_ARG uint8_t reg, uint8_t value);
uint8_t pico9918_v9938_status_peek(PICO9918_INST_ARG uint8_t reg);
void pico9918_v9938_status_read(PICO9918_INST_ARG uint8_t reg);
void pico9918_v9938_reset(PICO9918_INST_ONLY_ARG);

/** \brief the address of expansion RAM on a build without it */
#define PICO9918_V9938_NO_ADDR 0xFFFFFFFFu

/** \brief the address of the next host access, and expansion RAM under R#45 MXC */
PICO9918_INLINE_HOT uint32_t pico9918_v9938_cpu_addr_impl(PICO9918_INST_ONLY_ARG)
{
  const pico9918_t* const bus = PICO9918_BUS(tms9918);
  uint32_t a                  = bus->currentAddress & 0x1FFFF;

  /* G6 and G7 interleave: even bytes in the first 64KB, odd in the second */
  if ((TMS_REGISTER(bus, TMS_REG_0) & 0x0A) == 0x0A) a = ((a << 16) | (a >> 1)) & 0x1FFFF;

  if (TMS_REGISTER(bus, PICO9918_V9938_REG_ARG) & PICO9918_V9938_R45_MXC)
  {
#if PICO9918_EXP_RAM
    a = 0x20000 | (a & 0xFFFF);
#else
    a = PICO9918_V9938_NO_ADDR;
#endif
  }
  return a;
}

/** \brief step the host address */
PICO9918_INLINE_HOT void pico9918_v9938_advance_impl(PICO9918_INST_ONLY_ARG)
{
  pico9918_t* const bus = PICO9918_BUS(tms9918);
  const uint32_t a      = bus->currentAddress;

  /* TRAP: the carry past A13 stays in the counter and never reaches R#14, against the V9938 guide,
     openMSX and MAME. TI disk DSRs write up to >3FFF and expect their next address set back in
     bank 0; carrying into R#14 hangs FunnelWeb's FW80 on a real TI-99/4A */
  if (TMS_REGISTER(bus, TMS_REG_0) & 0x0C)
    bus->currentAddress = (a + 1) & 0x1FFFF;
  else
    bus->currentAddress = (a & 0x1C000) | ((a + 1) & 0x3FFF);
}

/** \brief M5 M4 M3 M2 M1, the V9938's mode number: G4 0x0C, G5 0x10, G6 0x14, G7 0x1C */
#define PICO9918_V9938_MODE_BITS(T)                                                                \
  ((uint8_t)(((TMS_REGISTER(T, TMS_REG_0) & 0x0E) << 1) | ((TMS_REGISTER(T, TMS_REG_1) & 0x08) >> 2) | \
             ((TMS_REGISTER(T, TMS_REG_1) & 0x10) >> 4)))

pico9918_mode_t pico9918_v9938_mode(PICO9918_INST_ONLY_ARG);
int pico9918_v9938_lines(PICO9918_INST_ONLY_ARG);
void pico9918_v9938_bitmap_line(PICO9918_INST_ARG uint32_t y, uint8_t* pixels);
void pico9918_v9938_direct_lut(void);
uint32_t pico9918_v9938_border(PICO9918_INST_ONLY_ARG);
void pico9918_v9938_frame(PICO9918_INST_ONLY_ARG);
void pico9918_v9938_text2_blink(PICO9918_INST_ARG uint32_t y, uint8_t* pixels);
uint8_t pico9918_v9938_sprites(PICO9918_INST_ARG uint32_t y, uint8_t* pixels);
void pico9918_v9938_collide(PICO9918_INST_ARG uint32_t x, uint32_t hits, uint32_t y, uint32_t status);
#if PICO9918_V9958_BASE
void pico9918_v9958_shift(PICO9918_INST_ARG uint8_t* pixels, uint32_t words);
void pico9918_v9958_edge(PICO9918_INST_ARG uint8_t* pixels);
bool pico9918_v9958_yjk(PICO9918_INST_ONLY_ARG);
void pico9918_v9958_yjk_expand(uint32_t* dst, const uint8_t* src);
#endif

void pico9918_v9938_cmd_write(PICO9918_INST_ARG uint8_t reg, uint8_t value);
void pico9918_v9938_cmd_gpu(PICO9918_INST_ONLY_ARG);
void pico9918_v9938_cmd_status_read(PICO9918_INST_ARG uint8_t reg);
#if PICO9918_GPU_BUDGETED
uint32_t pico9918_v9938_cmd_pay(PICO9918_INST_ARG uint32_t budget);
#endif
#endif

#if PICO9918_V9938_BASE
typedef uint32_t TableAddr;
#else
typedef uint16_t TableAddr;
#endif

/** \brief sprite attribute table base address */
static inline TableAddr tmsSpriteAttrTableAddr(pico9918_t* tms9918)
{
#if PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(tms9918))
    return ((TableAddr)(TMS_REGISTER(tms9918, PICO9918_V9938_REG_SPR_ATTR_HI) & PICO9918_V9938_R11_SPR_ATTR_HI) << 15) |
           ((TableAddr)TMS_REGISTER(tms9918, TMS_REG_SPRITE_ATTR_TABLE) << 7);
#endif
  return (TMS_REGISTER(tms9918, TMS_REG_SPRITE_ATTR_TABLE) & 0x7f) << 7;
}

/**
 * \brief write an address (mode = 1) to the tms9918
 *
 * data: the data (DB0 -> DB7) to send
 */
PICO9918_INLINE_HOT void pico9918_write_addr_impl(PICO9918_INST_ARG uint8_t data)
{
  pico9918_t* const bus = PICO9918_BUS(tms9918);

#if PICO9918_SMS_BASE
  if (PICO9918_BASE_ACTIVE(bus))
  {
#if PICO9918_V9938_BASE
    if (PICO9918_V9938_ACTIVE(bus))
      pico9918_v9938_write_ctrl(PICO9918_INST data);
    else
#endif
      pico9918_sms_write_ctrl(PICO9918_INST data);
    return;
  }
#elif PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(bus))
  {
    pico9918_v9938_write_ctrl(PICO9918_INST data);
    return;
  }
#endif
  if (bus->regWriteStage == 0)
  {
    /* first stage byte - either an address LSB or a register value */

    bus->regWriteStage0Value = data;
    bus->regWriteStage       = 1;
  }
  else
  {
    /* second byte - either a register number or an address MSB */

    if (data & 0x80) /* register */
    {
      /* the TMS9918A and F18A both ignore bit 6 here, so 11rrrrrr writes a register too */
      pico9918_write_reg_value_impl(PICO9918_INST data & 0xbf, bus->regWriteStage0Value);
    }
    else /* address */
    {
      bus->currentAddress = bus->regWriteStage0Value | ((data & 0x3f) << 8);
      if ((data & 0x40) == 0)
      {
        bus->readAheadBuffer =
          bus->vram.bytes[pico9918_cpu_vram_addr_impl(PICO9918_INST bus->currentAddress)];
        TMS_STATUS(bus, PICO9918_SR_REG_VALUE) = TMS_REGISTER(bus, data & 0x3f);
        bus->currentAddress += (int8_t)TMS_REGISTER(bus, PICO9918_REG_VRAM_INC); // increment register
      }
    }
    bus->regWriteStage = 0;
  }
}

/**
 * \brief is R#15's status-register select live?
 *
 * True on an F18A-unlocked device, and also on a locked V9938-base one - the V9938 has
 * R#15 in its base register set, so status select is not an unlock privilege there.
 *
 * The second disjunct is dead today and folds away: only the unlock sequence widens
 * `lockedMask` past 0x07, so a locked device cannot have had R#15 written whatever its
 * base. It is written base-aware so that V9938 support swaps a base rather than a
 * scattered condition.
 */
PICO9918_INLINE bool pico9918_status_select_active(PICO9918_INST_ONLY_ARG)
{
  return PICO9918_UNLOCKED(tms9918) || PICO9918_V99X8_BASE(tms9918->vdpBase);
}

/**
 * \brief THE single implementation of "a status register was just read" - shared by the
 * public read (pico9918_read_status_impl) and the CPU-interface read reconcile
 * (pico9918_status_read_reconcile_impl); see the entry shims for which side
 * effects each one owns.
 *
 * readReg: the selected status register (0..15)
 * readVal: the value the reader received
 *
 * SR0: clear only the flags that were actually seen set, out of the SR0 shadow
 *      the frame path latches into. A seen 5S additionally restores the sprite
 *      number field to 31 (the reset value) - the flag and its ID clear together.
 * SR1: bit 0 is the R#19 line-interrupt flag, clear-on-read.
 */
/* Defined below, and needed here: each read clears one of the two /INT sources, and the
   pin has to come back from the one that is left rather than be cleared. */
PICO9918_INLINE void pico9918_frame_sync_int_impl(PICO9918_INST_ONLY_ARG);

/* What the desktop PICO9918_HOST_SET_INT expands to, so it precedes every pin-write site. */
void pico9918_interrupt_dispatch(PICO9918_INST_ARG bool active);

PICO9918_INLINE_HOT void pico9918_status_read_core(PICO9918_INST_ARG uint8_t readReg, uint8_t readVal)
{
  if (readReg == PICO9918_SR_STATUS)
  {
    readVal &= (PICO9918_SR0_INT | PICO9918_SR0_5S | PICO9918_SR0_COLLISION);
    tms9918->frameStatus &= ~readVal; // Clear only the flags that were set
    if (readVal & PICO9918_SR0_5S)    // Was 5th Sprite flag set?
      tms9918->frameStatus |= 0x1f;   // Set sprite number to 31
    TMS_STATUS(tms9918, PICO9918_SR_STATUS) = tms9918->frameStatus;
#if PICO9918_SMS_BASE
    if (!PICO9918_SMS_ACTIVE(tms9918)) /* whose line flag went with the read */
#endif
      if ((readVal & PICO9918_SR0_INT) == 0) return; // frame source untouched
  }
  else if (readReg == PICO9918_SR_IDENT && (readVal & PICO9918_SR1_HF))
  {
    TMS_STATUS(tms9918, PICO9918_SR_IDENT) &= (uint8_t)~PICO9918_SR1_HF;
  }
  else
  {
    return;
  }

  pico9918_frame_sync_int_impl(PICO9918_INST_ONLY);
}

PICO9918_INLINE_HOT void pico9918_reset_access_flags_impl(PICO9918_INST_ONLY_ARG)
{
  tms9918->regWriteStage = 0;
  tms9918->palWriteStage = 0;
  TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_CONTROL) &= (uint8_t)~PICO9918_R47_DATA_PORT;
}

/**
 * \brief CPU-interface entry: the host's read-ahead already handed the CPU a value, so
 * this only applies the read's side effects. The host supplies both the value the
 * CPU saw and the register it came from (zero while status select is inactive).
 */
PICO9918_INLINE_HOT void pico9918_status_read_reconcile_impl(PICO9918_INST_ARG uint8_t readReg, uint8_t readVal)
{
#if PICO9918_SMS_BASE
  if (PICO9918_SMS_ACTIVE(tms9918))
  {
    /* both interrupts clear, and colour RAM stays selected */
    tms9918->regWriteStage = 0;
    TMS_STATUS(tms9918, PICO9918_SR_IDENT) &= (uint8_t)~PICO9918_SR1_HF;
    readReg = PICO9918_SR_STATUS;
  }
  else
#endif
  {
    pico9918_reset_access_flags_impl(PICO9918_INST_ONLY);

    if (!pico9918_status_select_active(PICO9918_INST_ONLY)) readReg = 0;
  }

  pico9918_status_read_core(PICO9918_INST readReg, readVal);
#if PICO9918_V9938_BASE
  if (readReg > 1 && PICO9918_V9938_ACTIVE(tms9918)) pico9918_v9938_status_read(PICO9918_INST readReg);
#endif
}

/**
 * \brief read from the status register
 *
 * Emulator-facing entry: fetches the value itself, then runs the same core.
 *
 * PICO9918_INLINE, not PICO9918_INLINE_HOT. The core it calls reaches
 * PICO9918_HOST_SET_INT, which on Pico is an SDK `static inline` gpio_put, and a
 * non-static inline may not call a static one - which is why every entry on this
 * surface is static. Its only caller is pico9918_read_status() in pico9918.c, the
 * external definition consumers link against.
 *
 * TWO BEHAVIOURS worth stating outright, because this is a public entry point and
 * no gate makes either visible:
 *
 * 1. Reading SR0 does NOT scrub the sprite-number field. It clears only the
 *    (INT|5S|COL) flags actually seen set, restoring the number to 31 only when 5S
 *    was among them. That follows the documented register layout: F is
 *    clear-on-read, but SP4-SP0 is a data field, not a flag.
 * 2. Reading either status register clears its own /INT source and then RE-DERIVES the
 *    pin from what is left, so the line is released only when the other source is not
 *    asserting either, and it is written only when the derived state differs from the
 *    shadow. A host running its own /INT plumbing alongside this call will see an
 *    unrequested pin write; such a host should drive the line from the library's state
 *    rather than in parallel with it.
 */
PICO9918_INLINE uint8_t pico9918_read_status_impl(PICO9918_INST_ONLY_ARG)
{
#if PICO9918_SMS_BASE
  if (PICO9918_SMS_ACTIVE(tms9918))
  {
    const uint8_t smsVal = TMS_STATUS(tms9918, PICO9918_SR_STATUS);
    pico9918_status_read_reconcile_impl(PICO9918_INST PICO9918_SR_STATUS, smsVal);
    return smsVal;
  }
#endif
  pico9918_reset_access_flags_impl(PICO9918_INST_ONLY);

  const uint8_t readReg = TMS_REGISTER(tms9918, PICO9918_REG_STATUS_SELECT) & PICO9918_R15_STATUS_NUM;
#if PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(tms9918))
  {
    const uint8_t v9938Val = pico9918_v9938_status_peek(PICO9918_INST readReg);
    pico9918_status_read_core(PICO9918_INST readReg, v9938Val);
    if (readReg > 1) pico9918_v9938_status_read(PICO9918_INST readReg);
    return v9938Val;
  }
#endif
  const uint8_t readVal = TMS_STATUS(tms9918, readReg);

  pico9918_status_read_core(PICO9918_INST readReg, readVal);

  return readVal;
}

/** \brief read from the status register without resetting it */
PICO9918_INLINE_HOT uint8_t pico9918_peek_status_impl(PICO9918_INST_ONLY_ARG)
{
  return TMS_STATUS(tms9918, PICO9918_SR_STATUS);
}

/**
 * \brief write data (mode = 0) to the tms9918
 *
 * data: the data (DB0 -> DB7) to send
 */
PICO9918_INLINE_HOT void pico9918_write_data_impl(PICO9918_INST_ARG uint8_t data)
{
  pico9918_t* const bus = PICO9918_BUS(tms9918);

#if PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(bus))
  {
    bus->regWriteStage   = 0;
    bus->readAheadBuffer = data;

    const uint32_t a = pico9918_v9938_cpu_addr_impl(PICO9918_INST_ONLY);
    if (a != PICO9918_V9938_NO_ADDR) bus->vram.bytes[a] = data;
    pico9918_v9938_advance_impl(PICO9918_INST_ONLY);
    return;
  }
#endif
  if (TMS_REGISTER(bus, PICO9918_REG_PALETTE_CONTROL) &
      PICO9918_R47_DATA_PORT) // data port is in palette mode
  {
#if PICO9918_SMS_BASE
    if (PICO9918_SMS_ACTIVE(bus))
    {
      pico9918_sms_write_cram(PICO9918_INST data);
      return;
    }
#endif
    if (bus->palWriteStage == 0)
    {
      bus->palWriteStage0Value = data & 0x0f;
      ++bus->palWriteStage;
    }
    else
    {
      bus->palWriteStage = 0;

      // this looks backwards because ARM is little-endian, TMS9900 is big-endian.
      PICO9918_PRAM(bus)[TMS_REGISTER(bus, PICO9918_REG_PALETTE_CONTROL) & PICO9918_R47_INDEX] =
        (bus->palWriteStage0Value) | (data << 8);
      bus->palDirty = 1;

      // reset data port palette mode
      if (TMS_REGISTER(bus, PICO9918_REG_PALETTE_CONTROL) & PICO9918_R47_AUTO_INC)
      {
        ++TMS_REGISTER(bus, PICO9918_REG_PALETTE_CONTROL);
      }
      else
      {
        TMS_REGISTER(bus, PICO9918_REG_PALETTE_CONTROL) &= (uint8_t)~PICO9918_R47_DATA_PORT;
      }
    }
  }
  else
  {
    bus->regWriteStage                                                         = 0;
    bus->readAheadBuffer                                                       = data;
    bus->vram.bytes[pico9918_cpu_vram_addr_impl(PICO9918_INST bus->currentAddress)] = data;
    bus->currentAddress += (int8_t)TMS_REGISTER(bus, PICO9918_REG_VRAM_INC); // increment register
  }
}


/** \brief read data (mode = 0) from the tms9918 */
PICO9918_INLINE_HOT uint8_t pico9918_read_data_impl(PICO9918_INST_ONLY_ARG)
{
#if PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(tms9918))
  {
    const uint8_t buffered = tms9918->readAheadBuffer;
    pico9918_v9938_fetch(PICO9918_INST_ONLY);
    return buffered;
  }
#endif
  tms9918->regWriteStage   = 0;
  uint8_t currentValue     = tms9918->readAheadBuffer;
  tms9918->readAheadBuffer =
    tms9918->vram.bytes[pico9918_cpu_vram_addr_impl(PICO9918_INST tms9918->currentAddress)];
  tms9918->currentAddress += (int8_t)TMS_REGISTER(tms9918, PICO9918_REG_VRAM_INC); // increment register
  return currentValue;
}

/** \brief refill the read-ahead buffer from the current address, publish it and advance */
PICO9918_INLINE_HOT void pico9918_read_ahead_data_impl(PICO9918_INST_ONLY_ARG)
{
  pico9918_t* const bus = PICO9918_BUS(tms9918);

#if PICO9918_V9938_BASE
  const bool v9938 = PICO9918_V9938_ACTIVE(bus);
  if (v9938)
  {
    const uint32_t a     = pico9918_v9938_cpu_addr_impl(PICO9918_INST_ONLY);
    bus->readAheadBuffer = (a != PICO9918_V9938_NO_ADDR) ? bus->vram.bytes[a] : 0xFF;
  }
  else
#endif
  {
    bus->readAheadBuffer =
      bus->vram.bytes[pico9918_cpu_vram_addr_impl(PICO9918_INST bus->currentAddress)];
  }

  /* TRAP: publish before the bookkeeping - the host's next read is waiting on this and nothing else */
  PICO9918_HOST_STATUS_VISIBLE();

#if PICO9918_V9938_BASE
  if (v9938)
  {
    bus->regWriteStage = 0;
    pico9918_v9938_advance_impl(PICO9918_INST_ONLY);
    return;
  }
#endif
  bus->regWriteStage = 0;
  bus->currentAddress += (int8_t)TMS_REGISTER(bus, PICO9918_REG_VRAM_INC); // increment register
}

/** \brief return the buffered value without reading VRAM or advancing the address */
PICO9918_INLINE_HOT uint8_t pico9918_read_data_no_inc_impl(PICO9918_INST_ONLY_ARG)
{
  return tms9918->readAheadBuffer;
}

#if PICO9918_V9938_BASE
/* port is (MODE1 << 1) | MODE. Ports 2 and 3 are the V9938's alone; anything else aliases them */
PICO9918_INLINE_HOT void pico9918_write_port_impl(PICO9918_INST_ARG uint8_t port, uint8_t data)
{
  uint8_t probe = PICO9918_BUS(tms9918)->config[PICO9918_CONF_MDE1_PROBE];

  if ((port & 2) | probe)
  {
    if (probe & PICO9918_MDE1_COUNT)
    {
      const uint8_t diff = (port ^ data) & 3;

      probe = (probe - 1) | (diff ? PICO9918_MDE1_INVERTED : 0) | (diff != 2 ? PICO9918_MDE1_PASS : 0);
      PICO9918_BUS(tms9918)->config[PICO9918_CONF_MDE1_PROBE] = probe;
      return;
    }
    if ((port & 2) && PICO9918_V9938_PORTS(PICO9918_BUS(tms9918)))
    {
      if (port & 1)
        pico9918_v9938_write_indirect(PICO9918_INST data);
      else
        pico9918_v9938_write_palette(PICO9918_INST data);
      return;
    }
  }

  if (port & 1)
  {
    pico9918_write_addr_impl(PICO9918_INST data);
  }
  else
  {
    pico9918_write_data_impl(PICO9918_INST data);
  }
}
#endif

/**
 * \brief whether /INT should be asserted
 *
 * Two independent sources, as on the F18A: the end-of-frame flag under R1's enable, and
 * the scanline flag under R0's. Neither gates the other - a program that wants only the
 * scanline interrupt turns R1's off - so the horizontal source cannot be folded into SR0.
 *
 * Neither is gated on being unlocked, which is the hardware's own shape. A device that
 * has never unlocked cannot arm the scanline source anyway: its locked mask sends a write
 * to register 19 to R3, R19 stays 0, and the line compare treats 0 as off. One that
 * unlocked and relocked keeps what it armed, and keeps interrupting on it.
 */
PICO9918_INLINE_HOT bool pico9918_interrupt_status_impl(PICO9918_INST_ONLY_ARG)
{
  return ((TMS_REGISTER(tms9918, TMS_REG_1) & TMS_R1_INT_ENABLE) &&
          (TMS_STATUS(tms9918, PICO9918_SR_STATUS) & PICO9918_SR0_INT)) ||
         ((TMS_STATUS(tms9918, PICO9918_SR_IDENT) & PICO9918_SR1_HF) &&
          (TMS_REGISTER(tms9918, TMS_REG_0) & TMS_R0_INT_SCANLINE));
}

/** \brief raise the interrupt flag in SR0 and the frame shadow */
PICO9918_INLINE_HOT void pico9918_interrupt_set_impl(PICO9918_INST_ONLY_ARG)
{
  tms9918->frameStatus |= PICO9918_SR0_INT;
  TMS_STATUS(tms9918, PICO9918_SR_STATUS) |= PICO9918_SR0_INT;
}

/**
 * \brief set status flag
 *
 * Writes the SR0 shadow too. SR0 has exactly one authoritative value: the frame
 * path latches into the shadow and publishes it, so a setter that moved only the
 * register would leave the next latch merging into a stale value.
 */
PICO9918_INLINE_HOT void pico9918_set_status_impl(PICO9918_INST_ARG uint8_t status)
{
  tms9918->frameStatus   = status;
  TMS_STATUS(tms9918, PICO9918_SR_STATUS) = status;
}

/* Frame interrupt / status state accessors
 * ----------------------------------------
 * frameInt / frameStatus / frameDoneInt are NOT exposed as extern variables: both
 * the CPU-interface handlers and the frame path mutate them, so going through the
 * Impl layer keeps ownership in one place.
 */

/* the SR0 latch the frame path merges into */
PICO9918_INLINE uint8_t pico9918_frame_status_impl(PICO9918_INST_ONLY_ARG)
{
  return tms9918->frameStatus;
}

/* current /INT pin state */
PICO9918_INLINE bool pico9918_frame_int_impl(PICO9918_INST_ONLY_ARG)
{
  return tms9918->frameInt;
}

/* has an interrupt been raised this frame? */
PICO9918_INLINE bool pico9918_frame_done_int_impl(PICO9918_INST_ONLY_ARG)
{
  return tms9918->frameDoneInt;
}

PICO9918_INLINE void pico9918_set_frame_done_int_impl(PICO9918_INST_ARG bool done)
{
  tms9918->frameDoneInt = done;
}

/* Frame counter and dropped-frame accounting
 * ------------------------------------------
 * Defined in pico9918_frame.c, which owns every write. The host only READS them,
 * which is what makes plain module globals behind inline accessors the right shape
 * here, rather than the instance fields the interrupt/status state uses: that state
 * is mutated by BOTH the bus-interface handlers and the frame path, so ownership has
 * to be forced through one place. Nothing outside this module writes these, so there
 * is no such split to arbitrate, and `pico9918_palette_lut` below is the precedent
 * for a library-owned global on the privileged Impl surface.
 *
 * The choice is measured, not stylistic. The scanline path reads the count three
 * times per border scanline and must not gain work. As instance fields the offsets
 * land past the 64KB vram union, so each read needs a literal-pool offset AND the
 * instance base - two instructions more in the scanline path and two in the GPIO IRQ
 * handler, verified by building it both ways. As globals the pool holds the address
 * directly.
 *
 * Not volatile and not guarded: all writes are on core 1 (the frame path and the
 * reset IRQ, which is also core 1), and every reader is on core 1 too.
 */
extern int pico9918_frame_count;
extern int pico9918_dropped_frames_count;

#if PICO9918_DIAG_GPU_FRAME_COUNTER
/* GPU frames observed at end of frame, read by the diag overlay's GPU-frames row -
   which is why it is on this surface rather than a file static: the frame module
   writes it and the overlay reads it directly. */
extern uint32_t pico9918_gpu_frame_count;
#endif

/* Read-only from the host's point of view: the frame module owns the increment and
   the reset, and advances the global directly - the end-of-frame sequence is
   internal to it. The host's scanline reads this as the splash animation clock and
   the startup-diagnostics threshold. */
PICO9918_INLINE int pico9918_frame_count_impl(PICO9918_INST_ONLY_ARG)
{
  return pico9918_frame_count;
}

/* console-reset entry for the frame counter. Deliberately does NOT clear the
   dropped-frame window, and does NOT clear pico9918_valid_writes: the dropped-frame
   count is a rolling 16-frame average that is allowed to span a reset, and
   validWrites is a once-per-run latch whose consumers (the splash hand-off, the
   startup diagnostics screen) must not be re-armed by a console reset. */
PICO9918_INLINE void pico9918_frame_reset_count_impl(PICO9918_INST_ONLY_ARG)
{
  pico9918_frame_count = 0;
#if PICO9918_DIAG_GPU_FRAME_COUNTER
  pico9918_gpu_frame_count = 0;
#endif
}

/* Vertical geometry and the display-enable latch
 * ----------------------------------------------
 * Defined in pico9918_frame.c alongside the frame counter, for consistency of
 * ownership. Unlike the frame counter, globals are NOT cheaper here: MEASURED both
 * ways, instance fields make the scanline path two instructions SHORTER, and
 * inspecting the two disassemblies that difference is register-allocation churn in
 * the prologue rather than address arithmetic at the read sites. A codegen
 * coin-flip, not a structural cost - so do not assume either form is free without
 * looking.
 *
 * Globals are used because they match the frame counter these sit beside: one module
 * owns one kind of state one way.
 *
 * Not volatile and not guarded: the frame module is the only writer and the host's
 * scanline the only reader, both on core 1. */
extern int pico9918_v_pixels;
extern uint32_t pico9918_v_border;
extern bool pico9918_valid_writes;
extern uint8_t pico9918_v_scale;
extern uint16_t pico9918_v_virtual;

/* The border colour word the border-fill DMA instance reads. Declared here only so
   pico9918.c's initLookups() can point the fill
   instance at it: the frame module owns the storage, the placement and every write,
   and the init site owns every fill instance. Not an accessor, because there is
   nothing to accessorise - the one out-of-module user needs its ADDRESS, once, at
   init. Placement is .scratch_y; see the definition. */
extern uint32_t pico9918_border_bg;

/* Active VDP display lines, and the top border offset in virtual lines. Written
   once per frame by pico9918_frame_geometry; read by the host's scanline for its
   border test and for the overlay geometry it forwards.

   vBorder is UNSIGNED, and that is load-bearing rather than incidental - see the
   narrowing note on pico9918_frame_geometry_t in pico9918_frame.h. */
PICO9918_INLINE int pico9918_v_pixels_impl(PICO9918_INST_ONLY_ARG)
{
  return pico9918_v_pixels;
}

PICO9918_INLINE uint32_t pico9918_v_border_impl(PICO9918_INST_ONLY_ARG)
{
  return pico9918_v_border;
}

/* Has the VDP display been enabled at all since power-on or the last console
   reset? Latched by pico9918_frame_end on the first frame that sees R1 bit 6 set,
   and never cleared - the splash hand-off and the startup diagnostics screen both
   hang off it and are once-per-run. */
PICO9918_INLINE bool pico9918_valid_writes_impl(PICO9918_INST_ONLY_ARG)
{
  return pico9918_valid_writes;
}

/* Dropped frames over the trailing 16-frame window.
 *
 * RETAINED with no in-tree caller, deliberately: the frame module owns the counter
 * and runs the diagnostics refresh, so it reads its own global directly. The
 * accessor stays because the counter is a documented part of what this module
 * accounts for, and an integrator driving frames has no other way to read it.
 * Compare pico9918_frame_count_impl, which the host does read. */
PICO9918_INLINE int pico9918_dropped_frames_impl(PICO9918_INST_ONLY_ARG)
{
  return pico9918_dropped_frames_count;
}

/* Function:  pico9918_frame_map_line_impl
 * ---------------------------------------
 * the interlace field mapping: which VDP line a given display line renders.
 *
 * y:      the line WITHIN THE DISPLAY REGION, i.e. after the top border has been
 *         subtracted. Not the raw VGA-encoded line: the scanline path applies the
 *         mapping only on its active arm, where y is already border-relative, and the
 *         mapping must see the same value it saw before the move.
 * field:  the field number, which the caller has already separated out of the raw y's
 *         bit 12 - it needs it on the border arm too.
 * interlaced / fieldOrder: the mode's interlace parameters.
 *
 * Applied ONLY under interlace AND double-rows; otherwise the VDP line is y unchanged
 * and the field number is DISCARDED. The two fields interleave the doubled VDP line
 * space, and fieldOrder selects which field takes the even lines.
 *
 * An inline function rather than four lines inside pico9918_frame_scanline, and the
 * reason is the gate, not tidiness. The golden frame surface's mapping group calls
 * THIS, so it compares the shipping code against its own independent model. The
 * scanline as a whole cannot serve that purpose - it does DMA and renders a line.
 * This is the smallest thing that can.
 *
 * PICO9918_INLINE, so its one library caller inlines it and the per-scanline path is
 * unchanged.
 *
 * The `y * 2 + (field ^ fieldOrder)` FUSION IS DELIBERATE and must not be decomposed
 * into explicit even/odd cases. The harness's independent reference does exactly that
 * decomposition, and its whole value is that it does not share this algebra. */
PICO9918_INLINE uint16_t pico9918_frame_map_line_impl(PICO9918_INST_ARG uint16_t y, uint8_t field,
                                                      bool interlaced, uint8_t fieldOrder)
{
  uint16_t tmsY = y;
#if PICO9918_V9938_BASE
  if (interlaced && PICO9918_DOUBLE_ROWS(tms9918))
#else
  if (interlaced && (TMS_REGISTER(tms9918, TMS_REG_0) & TMS_R0_DOUBLE_ROWS))
#endif
    tmsY = y * 2 + (field ^ fieldOrder);
  return tmsY;
}

/**
 * \brief recompute the interrupt state and, only if it changed, drive the pin.
 *
 * The single place the /INT pin is asserted or released from a recomputation.
 * Both the post-write reconcile and updateInterrupts' tail need exactly this.
 */
PICO9918_INLINE void pico9918_frame_sync_int_impl(PICO9918_INST_ONLY_ARG)
{
  bool newInt = pico9918_interrupt_status_impl(PICO9918_INST_ONLY);
  if (newInt != tms9918->frameInt)
  {
    tms9918->frameInt = newInt;
    PICO9918_HOST_SET_INT(newInt);
  }
}

/**
 * \brief bring /INT into agreement after a write that can change the predicate. An R1
 * interrupt enable/disable must take effect at once - updateInterrupts only runs on
 * active scanlines and at the trigger line, so without this a border-time R1 mask would
 * leave /INT stuck asserted.
 *
 * Called from pico9918_write_reg_value_impl, which is the one place that knows which
 * register a write actually landed on. A staged first byte and an address set cannot
 * reach the predicate, so neither pays for this.
 */
PICO9918_INLINE void pico9918_write_reconcile_int_impl(PICO9918_INST_ONLY_ARG)
{
  pico9918_frame_sync_int_impl(PICO9918_INST_ONLY);
}

/**
 * \brief console-reset entry for the interrupt/status state. frameDoneInt resets to
 * TRUE, not false: it suppresses the end-of-frame fallback interrupt until the
 * next frame starts cleanly.
 *
 * Does NOT drive the pin - the reset handler's tail order is load-bearing (host
 * read-ahead push and other non-VDP work run between this and the pin write), so
 * the caller issues PICO9918_HOST_SET_INT at its own point.
 */
PICO9918_INLINE void pico9918_frame_reset_int_impl(PICO9918_INST_ONLY_ARG)
{
  pico9918_set_status_impl(PICO9918_INST 0x00);
  tms9918->frameInt     = false;
  tms9918->frameDoneInt = true;
}


/* Palette LUT (pico9918_palette.c)
 * -----------------------------------
 * 256 entries consumed by PICO9918_EXPAND_INDEXED. Regular SRAM, not a scratch
 * bank - placement preserved from the firmware.
 *
 * They are here, on the library-internal impl surface, because that is where
 * library-internal state belongs and they have in-library consumers: the frame module's
 * scanline reads the LUT and drives both rebuild triggers, and the golden harness drives
 * the same rebuild decision directly (test/golden/golden.c, the post-palette scene
 * surface - which is what makes palDirty observable at all).
 *
 * HOST CODE MAY REFERENCE THE LUT FOR EXACTLY ONE THING: pointing an RP2040's
 * interpolators at it, which PICO9918_EXPAND_INIT does. They are per-core state and the
 * library does not know which core will expand lines, so the call belongs to whoever
 * starts that core - pico9918's src/palette.c. A library entry point for it would put a
 * boot-time call in this RAM-resident TU to save a host two lines, and the scanline path
 * pays for what lands here. */
extern PICO9918_PALETTE_LUT_T __aligned(4) pico9918_palette_lut[256];

#if !PICO9918_SINGLE_INSTANCE
extern const pico9918_t* pico9918_palette_owner;
#endif

void pico9918_palette_regenerate(PICO9918_INST_ARG bool packedNibbles);

/**
 * \brief apply the config block's VDP-side effects: registers 50 and 30, the
 * palette unpack, and the derived PICO9918_CONF_DIAG summary byte
 *
 * A settings block is a PICO9918 thing, so the effects land only on a personality that
 * has the config port. On an F18A those registers and that palette are the guest's
 * alone, and a block read from host storage must not touch them.
 *
 * What it writes is a power-on default, not an owner: it runs when the block is loaded
 * and after a reset has cleared the register file, and a later write to register 50 or
 * 30 stands on every personality.
 *
 * Host-side effects stay with the host.
 *
 * Internal: it leaves configDirty set, so a host reaching it directly gets the block
 * applied again at the next end of frame. Hosts want apply_now or schedule_apply.
 */
void pico9918_config_apply(PICO9918_INST_ONLY_ARG);

#if PICO9918_BUILD_DEBUG_API
/* The mode cache is refreshed on entry to a scanline and read before one by
 * pico9918_frame.c, so a debug register write landing between the two would leave
 * pico9918_display_mode answering with the old geometry for a line. In pico9918.c
 * because the cache and the decode are both file-static there. */
void pico9918_debug_sync_mode_impl(PICO9918_INST_ONLY_ARG);
#endif

/* Does the LUT need rebuilding?
 *
 * SR2 bit 7 is F18A-SPECIFIC (the GPU busy flag): the GPU may have written
 * palette registers behind our back, so a rebuild is forced while it runs.
 * V9938's S#2 bit 7 is TR, which idles at 1 - under the V9938 base this must
 * be gated per base (step 6) or the palette would rebuild every scanline. */
PICO9918_INLINE bool pico9918_palette_dirty(PICO9918_INST_ONLY_ARG)
{
#if !PICO9918_SINGLE_INSTANCE
  /* the converted palette is one module-level LUT, so it belongs to whoever rebuilt it
     last: a second instance in the same mode would otherwise draw the first one's colours */
  if (pico9918_palette_owner != tms9918) return true;
#endif
#ifdef PICO_BUILD
  return tms9918->palDirty || (TMS_STATUS(tms9918, PICO9918_SR_GPU) & 0x80);
#else
  /* No MPU palette guard off a board (gpu.h), so a GPU write announces itself nowhere. */
  return true;
#endif
}
