/**
 * \file
 * \brief pico9918-core - GPU privileged surface
 *
 * Copyright (c) 2021 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * The GPU entries that need the private instance layout, kept out of gpu/gpu.h so
 * that header stays public. The include rule this serves: an emulator includes
 * pico9918.h plus the platform/host header and nothing under impl/. Putting the
 * one-line pico9918_gpu_trigger below on the public header would pull the whole
 * private struct onto that surface for a single store.
 *
 * Privileged, like the rest of impl/. Do not include from an emulator.
 */

#pragma once

#include "pico9918_priv.h"

/* orders gpuCommand against R56 and restart, which the two cores each write */
#ifdef PICO_BUILD
#include "hardware/sync.h"
#define PICO9918_GPU_DMB() __dmb()
#else
#define PICO9918_GPU_DMB() ((void)0)
#endif

/* gpuCommand: what the last command was, under a count that makes each one a new value
     bit 0  the program stops
     bit 1  the PC comes from R54 and R55 */
#define PICO9918_GPU_CMD_STOP 0x01
#define PICO9918_GPU_CMD_LOAD 0x02
#define PICO9918_GPU_CMD_STEP 0x10

/** \brief post a command, with nothing armed. TRAP: ahead of the R56 store it goes with, which core 0 reads first */
PICO9918_INLINE void pico9918_gpu_command(PICO9918_INST_ARG uint32_t flags)
{
  tms9918->restart = 0;
  PICO9918_GPU_DMB();
  tms9918->gpuCommand = (uint16_t)(((tms9918->gpuCommand | (PICO9918_GPU_CMD_STEP - 1)) + 1) | flags);
  PICO9918_GPU_DMB();
}

/** \brief the start address R54 and R55 hold */
PICO9918_INLINE uint16_t pico9918_gpu_entry(PICO9918_INST_ONLY_ARG)
{
  return (uint16_t)(((TMS_REGISTER(tms9918, PICO9918_REG_GPU_PC_MSB) << 8) |
                     TMS_REGISTER(tms9918, PICO9918_REG_GPU_PC_LSB)) &
                    0xFFFE);
}

/*
 * Trigger the GPU to (re)start execution at the current gpuAddress.
 * Safe to call from the main/IRQ context.
 *
 * Every caller is inside the library: pico9918_frame.c is the only user, and it
 * already includes impl/.
 */
PICO9918_INLINE void pico9918_gpu_trigger(PICO9918_INST_ONLY_ARG)
{
  tms9918->restart = 1;
}

#if PICO9918_V9938_BASE
/* the byte behind an address of the debug span, which has the PICO9918's GPU map shape */
uint8_t* pico9918_gpu_mem_at(PICO9918_INST_ARG uint32_t addr);
#endif

#if PICO9918_GPU_BUDGETED

/* A slice for an armed program. In gpu.c because it steps the core; the gpuSlice test
   is here so a host driving the GPU itself pays a load and a branch, not a call. */
void pico9918_gpu_run_slice(PICO9918_INST_ONLY_ARG);

/* Re-derive the slice from the rate for this frame's line count and refresh. */
void pico9918_gpu_note_frame(PICO9918_INST_ARG uint32_t lines, float frameRateHz);

PICO9918_INLINE void pico9918_gpu_service(PICO9918_INST_ONLY_ARG)
{
  if (tms9918->gpuSlice) pico9918_gpu_run_slice(PICO9918_INST_ONLY);
}

#else

/* An unbudgeted core is a board's, which runs the GPU on a core of its own - so the call
   sites stay unguarded and these fold away, rather than leaving the scanline path a test
   that can never be true. */
PICO9918_INLINE void pico9918_gpu_service(PICO9918_INST_ONLY_ARG)
{
  (void)tms9918;
}

PICO9918_INLINE void pico9918_gpu_note_frame(PICO9918_INST_ARG uint32_t lines, float frameRateHz)
{
  (void)tms9918;
  (void)lines;
  (void)frameRateHz;
}

#endif
