/**
 * \file
 * \brief pico9918-core - frame module
 *
 * Copyright (c) 2021 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Per-frame / per-scanline sequencing: the interrupt/status latch merge, the
 * vertical porch, the end-of-frame interrupt and trigger line, the true end of
 * frame, and the vertical geometry it derives.
 *
 * It lands in a .c rather than on the Impl inline surface because a real function
 * here costs nothing extra: every call site already reaches it with a `bl`.
 * Inlining it into its three callers - one of them the per-scanline path - would
 * ADD per-scanline code, not remove a call. The entries the host reaches through a
 * VGA function pointer are calls for the same reason.
 */

#include "impl/pico9918_priv.h"
#include "pico9918_frame.h"
/* pico9918_gpu_trigger, the ONLY GPU entry this module uses - so gpu/gpu.h is not
   included here; the GPU time accessors it declares belong to the diagnostics
   overlay. */
#include "impl/pico9918_gpu_priv.h"
#include "overlay/diag.h"
#include "overlay/splash.h"

/* Frame counter and dropped-frame accounting - declared on the Impl surface, which
   carries the ownership and placement rationale. The window itself is a file static
   because nothing outside this module reads it; only the running total is exposed. */
int pico9918_frame_count                = 0;
int pico9918_dropped_frames_count        = 0;
static bool dropped_frames[16] = {0};

/* Vertical geometry and the display-enable latch. Also declared on the Impl
   surface - same rationale, same measurement. */
int pico9918_v_pixels      = 192;
uint32_t pico9918_v_border = 0;
bool pico9918_valid_writes = false;

/* What pico9918_frame_output_line maps an output line through. Seeded progressive. */
uint8_t pico9918_v_scale    = 2;
uint16_t pico9918_v_virtual = 240;

#if PICO9918_DIAG_GPU_FRAME_COUNTER
/* GPU frames observed at end of frame. Opt-in, and it sits with the accumulation
   that feeds it: the increment is per-frame and the reset is on console reset,
   both in this module. */
uint32_t pico9918_gpu_frame_count = 0;
#endif

/* Host late-config-reload hook - see the header for the contract, and for why this
   is a pointer rather than a tier-1 op. pico9918.h carries why only the storage
   differs between the two builds. */
#if PICO9918_SINGLE_INSTANCE
static struct
{
  pico9918_config_reload_fn fn;
  void* userdata;
} configReload;
#define CONFIG_RELOAD_CB configReload
#else
#define CONFIG_RELOAD_CB tms9918->configReload
#endif

/* The border colour the border-fill DMA reads. THE SCRATCH PLACEMENT IS
   LOAD-BEARING: `.scratch_y` is one of the RP2040's two single-cycle SRAM banks,
   and a silent fallthrough to striped SRAM is a real per-scanline loss that no
   functional test can see.

   Not static, because the fill instance that reads it is configured in
   pico9918.c's initLookups(), alongside the library's own fill - one init site
   for both, never lazily. Declared on the Impl surface with the module's other
   globals rather than reached for by an extern at the use site. */
PICO9918_SECTION_SCRATCH_Y(buffer) uint32_t pico9918_border_bg;

void pico9918_frame_set_config_reload_callback(PICO9918_INST_ARG pico9918_config_reload_fn cb, void* userdata)
{
  CONFIG_RELOAD_CB.fn       = cb;
  CONFIG_RELOAD_CB.userdata = userdata;
}

static inline void configReloadFire(PICO9918_INST_ONLY_ARG)
{
  if (CONFIG_RELOAD_CB.fn) CONFIG_RELOAD_CB.fn(tms9918, CONFIG_RELOAD_CB.userdata);
}

/**
 * \brief merge newly raised status flags into the SR0 latch, publish it, and bring the
 * /INT pin into agreement. See the header for the parameter contract.
 *
 * The internal sequence is load-bearing at two points and must not be reordered:
 *
 *  - the three-way merge below is the v1.2.0 semantics, not a simplification of
 *    it. Each branch differs in what it lets through and what it preserves;
 *  - the status publish (PICO9918_HOST_STATUS_VISIBLE) happens BEFORE the pin sync,
 *    so a host CPU that takes the interrupt cannot read a stale status.
 *
 * A scanline that changes neither SR0 nor the pin skips all three. That is an
 * equivalence rather than an approximation: set_status writes both SR0 copies, which
 * every writer in the library keeps in lockstep, so rewriting the value already there
 * changes neither; sync_int already compares against the latched pin, and the guard's
 * second term is exactly its own test; and the published word moves only with SR0 or
 * with the read-ahead byte, which belongs to the host's bus handlers and is published
 * by them after every access. A host that latches SR0 behind the library's back -
 * pico9918_set_status(), say - therefore owns its own publish; the frame path no
 * longer covers for it on the next scanline.
 */

/** \brief the three-way SR0 merge, alone: what the latch becomes, with no side effects */
static inline uint8_t frameMergeStatus(PICO9918_INST_ARG uint8_t currentStatus, uint8_t tempStatus)
{
  if (currentStatus & PICO9918_SR0_INT)
  {
#if PICO9918_SMS_BASE
    if (PICO9918_SMS_ACTIVE(tms9918)) return (uint8_t)(currentStatus | tempStatus);
#endif
    return (uint8_t)(currentStatus | (tempStatus & PICO9918_SR0_COLLISION));
  }
  if (currentStatus & PICO9918_SR0_5S)
  {
    // 5S already latched - preserve existing ID, OR in any new flags (INT, 5S, COL)
    return (uint8_t)(currentStatus | (tempStatus & 0xe0));
  }
  return (uint8_t)((currentStatus & 0xe0) | tempStatus);
}

void pico9918_frame_update_interrupts(PICO9918_INST_ARG uint8_t tempStatus)
{
  /* LOAD-BEARING: tested BEFORE the critical section, never inside it. That window's
     length is the host's sustained read floor, so a scanline with nothing to publish
     must not open one at all. Unmasked is sound because the only concurrent writer is
     the host's status-read handler, which clears and syncs for itself. */
  const uint8_t seenStatus = pico9918_frame_status_impl(PICO9918_INST_ONLY);
  if (frameMergeStatus(PICO9918_INST seenStatus, tempStatus) == seenStatus &&
      pico9918_interrupt_status_impl(PICO9918_INST_ONLY) == pico9918_frame_int_impl(PICO9918_INST_ONLY))
  {
    return;
  }

  PICO9918_HOST_ENTER_CRITICAL();
  const uint8_t currentStatus = pico9918_frame_status_impl(PICO9918_INST_ONLY);
  const uint8_t mergedStatus  = frameMergeStatus(PICO9918_INST currentStatus, tempStatus);

  pico9918_set_status_impl(PICO9918_INST mergedStatus);
  PICO9918_HOST_STATUS_VISIBLE();

  pico9918_frame_sync_int_impl(PICO9918_INST_ONLY);
  PICO9918_HOST_EXIT_CRITICAL();
}

/** \brief see the header. */
void pico9918_frame_porch(PICO9918_INST_ONLY_ARG)
{
  PICO9918_BLANKING(tms9918) = 1;   // V
  PICO9918_SCANLINE(tms9918) = 255; // F18A value for vsync
  TMS_STATUS(tms9918, PICO9918_SR_RASTER_LINE) = 255;
}

/**
 * \brief see the header.
 *
 * The configDirty consumption is a CHECK-THEN-CLEAR on a non-volatile flag written
 * from the other core (the register path sets it on core 1, the host's config load
 * on core 0) and consumed here. Deliberately left alone: the worst case is a config
 * apply deferred by one frame.
 */
void pico9918_frame_raise_end_of_frame_int(PICO9918_INST_ONLY_ARG)
{
  pico9918_set_frame_done_int_impl(PICO9918_INST true);
  TMS_STATUS(tms9918, PICO9918_SR_IDENT) |= PICO9918_SR1_BLANK;
  if (TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED2) & PICO9918_R50_GPU_VSYNC)
  {
    pico9918_gpu_trigger(PICO9918_INST_ONLY);
  }

  if (tms9918->configDirty)
  {
    tms9918->configDirty = false;

    /* invokes the config-applied callback, which owns the VGA-side write */
    pico9918_config_apply(PICO9918_INST_ONLY);
    pico9918_diag_config_updated(PICO9918_INST_ONLY);
  }

  uint32_t tempStatus = PICO9918_SR0_INT;

  /* TRAP: an F18A's scan counter reads zero here, so only a device limited like a TMS9918A names a sprite */
  bool named = TMS_REGISTER(tms9918, PICO9918_REG_MAX_SCAN_SPRITES) == MAX_SCANLINE_SPRITES;

#if PICO9918_V9938_BASE
  /* M4 or M5 selects sprite mode 2, whose table has another layout */
  if (PICO9918_V9938_ACTIVE(tms9918) && (TMS_REGISTER(tms9918, TMS_REG_0) & 0x0C)) named = false;
#endif
#if PICO9918_SMS_BASE
  if (PICO9918_SMS_ACTIVE(tms9918) && (TMS_REGISTER(tms9918, TMS_REG_0) & PICO9918_SMS_R0_M4))
  {
    named = false;
    tempStatus |= PICO9918_SR0_SPRITE_NUM;
  }
#endif

  if (named)
  {
    const uint8_t* spriteAttr = tms9918->vram.bytes + tmsSpriteAttrTableAddr(tms9918);

    while (*spriteAttr != LAST_SPRITE_YPOS && tempStatus < (PICO9918_SR0_INT | PICO9918_SR0_SPRITE_NUM))
    {
      spriteAttr += SPRITE_ATTR_BYTES;
      ++tempStatus;
    }
  }

  pico9918_frame_update_interrupts(PICO9918_INST (uint8_t)tempStatus);
}

/** \brief see the header. It takes no display line: the body never reads one. */
void pico9918_frame_end_of_scanline(PICO9918_INST_ONLY_ARG)
{
  if (!pico9918_frame_done_int_impl(PICO9918_INST_ONLY))
  {
    bool droppedFrame = pico9918_frame_status_impl(PICO9918_INST_ONLY) & PICO9918_SR0_INT;
    pico9918_dropped_frames_count += droppedFrame - dropped_frames[pico9918_frame_count & 0xf];
    dropped_frames[pico9918_frame_count & 0xf] = droppedFrame;

    pico9918_frame_raise_end_of_frame_int(PICO9918_INST_ONLY);
  }
}

/**
 * \brief see the header.
 *
 * Three things about this expression are deliberately NOT tidied:
 *
 *  - the yScale-conditional structure. vPixelScale and vVirtualPixels are
 *    rewritten only when yScale > 1, and the vPixels doubling is gated on the SAME
 *    condition. Under interlace the host owns the first two and vPixels must NOT
 *    double - the two fields already supply the second set of lines;
 *  - the shift-by-bool algebra (`yScale - (bool)doubleRows`, `<< (bool)doubleRows`).
 *    The golden frame surface's reference deliberately decomposes this into
 *    explicit cases so the two do not share the algebra; rewriting it here to look
 *    like the reference would destroy that independence;
 *  - the SIGNED intermediate for the border. SCART NTSC in row-30 mode makes it
 *    negative and the narrowing to uint32_t is the shipping behaviour, pinned at
 *    geom-scart-ntsc-row30. A known defect, ruled won't-fix: the host's unsigned
 *    border test then sends all 220 lines down the border path. Do not "fix" it
 *    here.
 *
 * yScale is derived from `interlaced` rather than from a build-time DISPLAY_YSCALE.
 * A non-SCART build's DISPLAY_YSCALE is always 2 with interlaced false, so the
 * interlace-derived form covers both cases exactly and the library needs no
 * build-time host macro.
 */
pico9918_frame_geometry_t pico9918_frame_geometry(PICO9918_INST_ARG pico9918_frame_display_t* display)
{
  const int yScale = display->interlaced ? 1 : 2;

  if (yScale > 1)
  {
#if PICO9918_V9938_BASE
    bool doubleRows = PICO9918_DOUBLE_ROWS(tms9918);
#else
    bool doubleRows         = TMS_REGISTER(tms9918, TMS_REG_0) & TMS_R0_DOUBLE_ROWS;
#endif
#if PICO9918_SMS_BASE
    if (PICO9918_SMS_ACTIVE(tms9918)) doubleRows = false;
#endif
    display->vPixelScale    = yScale - (bool)doubleRows;
    display->vVirtualPixels = (display->displayPixels / yScale) << (bool)doubleRows;
  }

  /* Outside the conditional so both arms publish; under interlace these are the host's. */
  pico9918_v_scale   = display->vPixelScale;
  pico9918_v_virtual = display->vVirtualPixels;

  int baseRows      = (TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED1) & PICO9918_R49_ROW30) ? 30 : 24;
  pico9918_v_pixels = baseRows << 3;
  if (yScale > 1 && (TMS_REGISTER(tms9918, TMS_REG_0) & TMS_R0_DOUBLE_ROWS)) pico9918_v_pixels <<= 1;
#if PICO9918_V9938_BASE
  /* TRAP: R0 bit 3 is M5 on the V9938, not the PICO9918's double rows */
  if (PICO9918_V9938_ACTIVE(tms9918))
    pico9918_v_pixels = pico9918_v9938_lines(PICO9918_INST_ONLY)
                        << (yScale > 1 && PICO9918_V9938_IL_EO(tms9918));
#endif
#if PICO9918_SMS_BASE
  /* TRAP: R0 bit 3 shifts the sprites on the SMS, and is not the PICO9918's double rows */
  if (PICO9918_SMS_ACTIVE(tms9918)) pico9918_v_pixels = pico9918_sms_lines(PICO9918_INST_ONLY);
#endif
  pico9918_v_border = (display->vVirtualPixels - pico9918_v_pixels) / 2;
#if PICO9918_V9938_BASE
  if (PICO9918_V9938_ACTIVE(tms9918))
  {
    const int border = (int)pico9918_v_border;
    int adjust       = (TMS_REGISTER(tms9918, PICO9918_V9938_REG_ADJUST) >> 4 ^ 7) - 7;
    if (pico9918_v_pixels >= 384) adjust *= 2;
    if (adjust > border) adjust = border;
    if (adjust < -border) adjust = -border;
    pico9918_v_border = border + adjust;
  }
#endif

  pico9918_frame_geometry_t g;
  g.vPixels         = pico9918_v_pixels;
  g.vBorder         = pico9918_v_border;
  g.triggerScanline = pico9918_v_border + pico9918_v_pixels;
  return g;
}

/**
 * \brief see the header. It takes no frame number: the cadence and the thresholds all run
 * off this module's own frame counter, which - unlike the VGA layer's frame number -
 * resets on console reset.
 *
 * The frame count is re-READ at each use rather than cached in a local. That is not
 * a style choice: the host's tier-1 critical section deliberately does not mask the
 * reset GPIO IRQ, which zeroes the counter, so a console reset landing mid-function
 * is observable and a cached copy would hide it.
 */
pico9918_frame_geometry_t pico9918_frame_end(PICO9918_INST_ARG float tempC, float frameRateHz,
                                       pico9918_frame_display_t* display)
{
  ++pico9918_frame_count;
#if PICO9918_DIAG_GPU_FRAME_COUNTER
  pico9918_gpu_frame_count += (TMS_STATUS(tms9918, PICO9918_SR_GPU) & 0x80) != 0;
#endif

  /* The slice is per scanline, so it moves with the line count and the refresh. */
  pico9918_gpu_note_frame(PICO9918_INST display->vVirtualPixels, frameRateHz);

  {
    static float tempAccum = 0.0f;
    tempAccum += tempC;
    if ((pico9918_frame_count & 0x3f) == 0) // every 64th frame
    {
      tempAccum /= 64.0f;
      pico9918_diag_set_temperature(tempAccum);
      uint8_t t4              = (uint8_t)(tempAccum * 4.0f + 0.5f);
      TMS_STATUS(tms9918, PICO9918_SR_TEMPERATURE) = t4;
      tempAccum               = 0.0f;
    }
  }

  if (!pico9918_valid_writes)
  {
    // has the display been enabled?
    if ((pico9918_valid_writes = (TMS_REGISTER(tms9918, TMS_REG_1) & TMS_R1_DISP_ACTIVE)) != 0)
    {
      pico9918_splash_allow_hide();
      if (pico9918_frame_count > PICO9918_FRAME_STARTUP_FRAMES)
      {
        // reset diagnostics and other settings back to defaults
        configReloadFire(PICO9918_INST_ONLY);
      }
    }
  }

  if (tms9918->config[PICO9918_CONF_DIAG] && PICO9918_HAS(tms9918, PICO9918_FEAT_OVERLAY))
  {
    pico9918_diag_set_frame_rate(frameRateHz);
    pico9918_diag_update(PICO9918_INST pico9918_frame_count);
  }

  // a missed last row leaves the end-of-frame interrupt owing
  if (!pico9918_frame_done_int_impl(PICO9918_INST_ONLY))
  {
    pico9918_frame_raise_end_of_frame_int(PICO9918_INST_ONLY);
  }

  return pico9918_frame_geometry(PICO9918_INST display);
}

/* A board draws each line's indices a slot early and holds them. The F18A fetches a line
   ahead and reads the palette as each pixel leaves, so a program the horizontal trigger wakes
   colours the line it is woken on: held, that line is converted a slot later, with the GPU
   having had the slot between. Off a board the GPU has its slice between the two instead.
   An SMS's line is never held either, as its interrupt is for the line after.
   A V9938's line is never held: its interrupt comes a line later, so its palette has no lead to give. */
#ifdef PICO_BUILD
#define FRAME_HOLD_LINE 1
static PICO9918_SECTION_SCRATCH_X(buffer) uint8_t __aligned(4) heldLine[SCANLINE_BYTES_MAX];
static bool heldPacked = false;
#if PICO9918_TEXT80_8BPP
static uint32_t heldBytes = TMS9918_PIXELS_X;
#else
#define heldBytes TMS9918_PIXELS_X
#endif
#else
#define FRAME_HOLD_LINE 0
#endif

/** \brief is the line two pixels to a byte? */
PICO9918_INLINE bool framePackedLine(PICO9918_INST_ONLY_ARG)
{
  const pico9918_mode_t mode = pico9918_display_mode_impl(PICO9918_INST_ONLY);
#if PICO9918_V9938_BASE
  if (mode == TMS_MODE_V9938_G5 || mode == TMS_MODE_V9938_G6) return true;
#endif
  return mode == TMS_MODE_TEXT80 && pico9918_line_bytes_impl(PICO9918_INST_ONLY) == TMS9918_PIXELS_X;
}

#if PICO9918_V9938_BASE
/** \brief the V9938's line interrupt: at the line's end, so what it changes is for the line after */
static PICO9918_NOINLINE void __time_critical_func(frameV9938LineInt)(PICO9918_INST_ARG uint32_t line)
{
  const uint32_t doubled = (uint32_t)pico9918_v_pixels_impl(PICO9918_INST_ONLY) >> 8;

  if ((uint8_t)(TMS_REGISTER(tms9918, PICO9918_REG_HORZ_INT_LINE) -
                TMS_REGISTER(tms9918, PICO9918_V9938_REG_VSCROLL)) == (line >> doubled))
  {
    if (!(line & doubled)) TMS_STATUS(tms9918, PICO9918_SR_IDENT) |= PICO9918_SR1_HF;
  }
  else if (!(TMS_REGISTER(tms9918, TMS_REG_0) & TMS_R0_INT_SCANLINE))
    TMS_STATUS(tms9918, PICO9918_SR_IDENT) &= (uint8_t)~PICO9918_SR1_HF;
}
#endif

/** \brief draw display line \p y as palette indices, if it is in the picture. Returns the microseconds it took */
PICO9918_INLINE uint32_t frameDrawLine(PICO9918_INST_ARG uint32_t y, uint8_t field,
                                       const pico9918_scanline_params_t* params, bool v9938, bool sms)
{
  const uint32_t line = y - pico9918_v_border_impl(PICO9918_INST_ONLY);

#if PICO9918_SMS_BASE
  if (sms) pico9918_sms_line_start(PICO9918_INST line);
#endif
  if (y < pico9918_v_border_impl(PICO9918_INST_ONLY)) return 0;

  const bool inPicture = line < pico9918_v_pixels_impl(PICO9918_INST_ONLY);

  PICO9918_BLANKING(tms9918)                   = !inPicture;
  PICO9918_SCANLINE(tms9918)                   = (uint8_t)line;
  TMS_STATUS(tms9918, PICO9918_SR_RASTER_LINE) = (uint8_t)line;

  /* as the line starts, on every line of the frame, rather than once it is drawn */
  if (!v9938 && !sms && (uint8_t)line && TMS_REGISTER(tms9918, PICO9918_REG_HORZ_INT_LINE) == (uint8_t)line)
  {
    TMS_STATUS(tms9918, PICO9918_SR_IDENT) |= PICO9918_SR1_HF;

    /* TRAP: the sprite number goes back in as it was, and nothing else. Zero would wipe it, and
       the whole byte could put back a frame interrupt the host has just read away */
    pico9918_frame_update_interrupts(PICO9918_INST pico9918_frame_status_impl(PICO9918_INST_ONLY) &
                                     PICO9918_SR0_SPRITE_NUM);
  }

  if (!inPicture) return 0;

  uint16_t tmsY =
    pico9918_frame_map_line_impl(PICO9918_INST (uint16_t)line, field, params->interlaced, params->interlacedFieldOrder);

  /* the previous line's capture reads the buffer this render is about to overwrite */
  PICO9918_LINE_CAPTURE_WAIT();
#if FRAME_HOLD_LINE
  PICO9918_COPY_WAIT(PICO9918_COPY);
#endif

  uint32_t renderTime = PICO9918_HOST_TIME_US();
  uint8_t tempStatus  = pico9918_scan_line(PICO9918_INST tmsY);
  renderTime          = PICO9918_HOST_TIME_US() - renderTime;

  PICO9918_LINE_CAPTURE((uint16_t)line, pico9918_v_pixels_impl(PICO9918_INST_ONLY),
                        pico9918_line_bytes_impl(PICO9918_INST_ONLY), pico9918_line_source_impl(PICO9918_INST_ONLY));

  /* TRAP: only when set. The host can take HF during the render, and an unconditional
     store could put back the flag it had just cleared */
  if (TMS_STATUS(tms9918, PICO9918_SR_IDENT) & PICO9918_SR1_BLANK)
    TMS_STATUS(tms9918, PICO9918_SR_IDENT) &= (uint8_t)~PICO9918_SR1_BLANK;

#if PICO9918_V9938_BASE
  if (v9938) frameV9938LineInt(PICO9918_INST line);
#endif
#if PICO9918_SMS_BASE
  /* TRAP: Mode 4's unused status bits read 1, which PGA Tour Golf depends on */
  if (sms && pico9918_display_mode_impl(PICO9918_INST_ONLY) == TMS_MODE_SMS_4) tempStatus |= PICO9918_SR0_SPRITE_NUM;
#endif

  pico9918_frame_update_interrupts(PICO9918_INST tempStatus);

  return renderTime;
}

/** \brief the raster is off the line, which is what wakes the GPU */
PICO9918_INLINE void frameLineDone(PICO9918_INST_ONLY_ARG)
{
  PICO9918_BLANKING(tms9918) = 1;

  if (TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED2) & PICO9918_R50_GPU_HSYNC)
  {
    pico9918_gpu_trigger(PICO9918_INST_ONLY);
  }

  /* Border lines too: a program paging in the vertical blank waits on exactly these. */
  pico9918_gpu_service(PICO9918_INST_ONLY);
}

#if FRAME_HOLD_LINE
/** \brief put the line just drawn aside, before the next one is drawn over it */
PICO9918_INLINE void frameHoldLine(PICO9918_INST_ONLY_ARG)
{
#if PICO9918_TEXT80_8BPP
  heldBytes = pico9918_line_bytes_impl(PICO9918_INST_ONLY);
#endif
  heldPacked = framePackedLine(PICO9918_INST_ONLY);

  PICO9918_COPY_SET_SRC(PICO9918_COPY, pico9918_line_source_impl(PICO9918_INST_ONLY));
  PICO9918_COPY_SET_DST(PICO9918_COPY, heldLine);
  PICO9918_COPY_TRIGGER(PICO9918_COPY, heldBytes / 4);
}
#endif

/**
 * \brief see the header. The per-scanline path - the function every gate in this project
 * exists to protect.
 *
 * The host's pending-display banner is deliberately not here. It is host code - host flash
 * state, a host trigger byte, centring against the host's own buffer width - and its only
 * ordering constraints are pixel ones: after the border fill and the splash, before the
 * diagnostics overlay. The host's overlay tail already sits there, and what runs between
 * touches no pixels, so the framebuffer is bit-identical either way.
 *
 * The return value is the border flag, and the host needs it to place that banner. "y is
 * small" is not the same test: in row-30 progressive mode vBorder is 0, so the rows the
 * banner occupies are active ones and a host that guessed would paint over the display.
 *
 * FOUR THINGS HERE MUST NOT BE TIDIED:
 *
 *  - the `bg` store BEFORE the border WAIT. The previous line's right-border fill may
 *    still be reading the source word when this line overwrites it. Benign - the
 *    value is the same on all but the frame a background register changes - and
 *    "fixing" it by waiting first adds a per-scanline stall the goldens cannot see;
 *  - the row-30 border test. The `TRAP:` below is a recorded, user-ruled won't-fix;
 *  - the SCART-NTSC negative-border underflow. vBorder is unsigned and row-30 on that
 *    timing makes it 4294967286, so this test sends all 220 lines down the border
 *    path and renders none. Pinned deliberately by the golden frame surface at
 *    geom-scart-ntsc-row30. Do not fix it here;
 *  - the frame count re-READ at each use rather than cached, for the reason
 *    pico9918_frame_end above states: the reset GPIO IRQ is not masked and zeroes it.
 */
bool __time_critical_func(pico9918_frame_scanline)(PICO9918_INST_ARG uint16_t y,
                                                 const pico9918_scanline_params_t* params, PICO9918_PIXEL_T* pixels)
{
  const uint32_t halfHBorder = (params->hVirtualPixels - TMS9918_PIXELS_X * 2) / 4;

  // for interlaced modes, bit 12 of y carries the field number (0=Field1, 1=Field2)
  const uint8_t field = (y >> 12) & 1;
  y                   = y & 0x0fff; // virtual line within the field (0..N-1)

  uint32_t* dPixels = (uint32_t*)pixels;

#if PICO9918_V9938_BASE
  const bool v9938 = PICO9918_V9938_ACTIVE(tms9918);
#else
  const bool v9938 = false;
#endif
#if PICO9918_SMS_BASE
  const bool sms = PICO9918_SMS_ACTIVE(tms9918);
#else
  const bool sms = false;
#endif
#if FRAME_HOLD_LINE
  const bool hold = !v9938 && !sms;
  if (!hold && y == 0x0fff) return true;
#endif

  uint32_t lineStart = PICO9918_HOST_TIME_US();

  if (y == 0)
  {
    pico9918_set_frame_done_int_impl(PICO9918_INST false);
#if PICO9918_V9938_BASE
    pico9918_v9938_frame(PICO9918_INST_ONLY);
    tms9918->v9938.lineCredit = PICO9918_V9938_FRAME_TICKS / params->vVirtualPixels;
#endif
  }
#if PICO9918_V9938_BASE
  tms9918->v9938.cmd.produced += tms9918->v9938.lineCredit;
#endif

#if FRAME_HOLD_LINE
  /* TRAP: the line is converted before frameLineDone, not after. A program that keeps two
     palettes and flips VR24 overwrites this line's as soon as it sees the blanking flag */
  const uint32_t renderTime = frameDrawLine(PICO9918_INST (y + hold) & 0x0fff, field, params, v9938, sms);
  const uint8_t* lineSource = hold ? heldLine : pico9918_line_source_impl(PICO9918_INST_ONLY);
  const uint32_t lineBytes  = hold ? heldBytes : pico9918_line_bytes_impl(PICO9918_INST_ONLY);
  const bool packedNibbles  = hold ? heldPacked : framePackedLine(PICO9918_INST_ONLY);
#else
  const uint32_t renderTime = frameDrawLine(PICO9918_INST y, field, params, v9938, sms);
  frameLineDone(PICO9918_INST_ONLY);
  const uint8_t* lineSource = pico9918_line_source_impl(PICO9918_INST_ONLY);
  const uint32_t lineBytes  = pico9918_line_bytes_impl(PICO9918_INST_ONLY);
  const bool packedNibbles  = framePackedLine(PICO9918_INST_ONLY);
#endif

  /* LOAD-BEARING: PRAM, not the LUT, which no top border has rebuilt yet. */
#if PICO9918_V9938_BASE
  if (v9938)
    pico9918_border_bg = pico9918_v9938_border(PICO9918_INST_ONLY);
  else
#endif
  pico9918_border_bg = PICO9918_PIXEL_PAIR(PICO9918_PIXEL_FROM_RGB12(PICO9918_PRAM(tms9918)
    [(TMS_REGISTER(tms9918, TMS_REG_FG_BG_COLOR) & 0x0f) |
     (packedNibbles ? 0 : (TMS_REGISTER(tms9918, PICO9918_REG_PALETTE_SELECT) & PICO9918_R24_TILE1_PS) << 4)]));

  PICO9918_FILL32_WAIT(PICO9918_FILL_BORDER);

  const bool border = y < pico9918_v_border_impl(PICO9918_INST_ONLY) ||
                      y >= (pico9918_v_border_impl(PICO9918_INST_ONLY) + pico9918_v_pixels_impl(PICO9918_INST_ONLY));

  /*** top and bottom borders ***/
  // TRAP: none of this runs in ROW30 mode. A ruled won't-fix, not an oversight - see
  // the note above this function, which lists it among what must not be tidied.
  if (border)
  {
    PICO9918_FILL32_SET_COUNT(PICO9918_FILL_BORDER, params->hVirtualPixels / 2);
    PICO9918_FILL32_TRIGGER(PICO9918_FILL_BORDER, dPixels);

    if (PICO9918_HAS(tms9918, PICO9918_FEAT_OVERLAY) &&
        (!pico9918_valid_writes_impl(PICO9918_INST_ONLY) ||
         (pico9918_frame_count_impl(PICO9918_INST_ONLY) < 600)))
    {
      PICO9918_FILL32_WAIT(PICO9918_FILL_BORDER);

      pico9918_splash_render(y, pico9918_frame_count_impl(PICO9918_INST_ONLY),
                           pico9918_v_border_impl(PICO9918_INST_ONLY),
                           pico9918_v_pixels_impl(PICO9918_INST_ONLY), params->vVirtualPixels, pixels);

      if (pico9918_frame_count_impl(PICO9918_INST_ONLY) > PICO9918_FRAME_STARTUP_FRAMES)
      {
        tms9918->config[PICO9918_CONF_DIAG]             = true;
        tms9918->config[PICO9918_CONF_DIAG_REGISTERS]   = true;
        tms9918->config[PICO9918_CONF_DIAG_CONFIG]      = true;
        tms9918->config[PICO9918_CONF_DIAG_PERFORMANCE] = true;
        tms9918->config[PICO9918_CONF_DIAG_PALETTE]     = false;
        tms9918->config[PICO9918_CONF_DIAG_ADDRESS]     = true;
      }
    }
  }
  else
  {
    uint32_t leftBorder = halfHBorder;
#if PICO9918_V9938_BASE
    if (v9938 && halfHBorder >= 8) leftBorder += ((TMS_REGISTER(tms9918, PICO9918_V9938_REG_ADJUST) & 0x0F) ^ 7) - 7;
#endif

    /*** left border ***/
    PICO9918_FILL32_SET_COUNT(PICO9918_FILL_BORDER, leftBorder);
    PICO9918_FILL32_TRIGGER(PICO9918_FILL_BORDER, dPixels);

    /*** main display region ***/
    if (pico9918_palette_dirty(PICO9918_INST_ONLY)) pico9918_palette_regenerate(PICO9918_INST packedNibbles);

    // convert all pixel data from color index to the host pixel format
#if PICO9918_V9958_BASE
    if (pico9918_v9958_yjk(PICO9918_INST_ONLY))
      pico9918_v9958_yjk_expand((uint32_t*)(dPixels + leftBorder), lineSource);
    else
#endif
#if PICO9918_TEXT80_8BPP
    if (lineBytes != TMS9918_PIXELS_X)
      PICO9918_EXPAND_INDEXED_WIDE(dPixels + leftBorder, lineSource, lineBytes, pico9918_palette_lut);
    else
#endif
      PICO9918_EXPAND_INDEXED(dPixels + leftBorder, lineSource, lineBytes, pico9918_palette_lut);

    // right border
    PICO9918_FILL32_WAIT(PICO9918_FILL_BORDER);
#if PICO9918_V9938_BASE
    PICO9918_FILL32_SET_COUNT(PICO9918_FILL_BORDER, 2 * halfHBorder - leftBorder);
#endif
    PICO9918_FILL32_TRIGGER(PICO9918_FILL_BORDER, dPixels + leftBorder + TMS9918_PIXELS_X);

    if (tms9918->config[PICO9918_CONF_DIAG] && PICO9918_HAS(tms9918, PICO9918_FEAT_OVERLAY))
    {
      PICO9918_FILL32_WAIT(PICO9918_FILL_BORDER);
      pico9918_diag_render_span(PICO9918_INST y, params->vVirtualPixels, pixels, leftBorder,
                                leftBorder + TMS9918_PIXELS_X);
    }
  }

#if FRAME_HOLD_LINE
  if (hold)
  {
    frameHoldLine(PICO9918_INST_ONLY);

    /* the line after a mode change needs the other layout, and the rebuild above took the flag that says so */
    if (heldPacked != packedNibbles) tms9918->palDirty = 1;
  }
  frameLineDone(PICO9918_INST_ONLY);
#endif

  if (!border)
  {
    PICO9918_LINE_NOTE_TIME(y - pico9918_v_border_impl(PICO9918_INST_ONLY), PICO9918_HOST_TIME_US() - lineStart);

    if (tms9918->config[PICO9918_CONF_DIAG_PERFORMANCE] && renderTime)
      pico9918_diag_update_render_time(renderTime, PICO9918_HOST_TIME_US() - lineStart);
  }

  return border;
}

/* One stop over a whole line, borders included. Parity by output line, not repeat index -
   that is stuck at zero when vPixelScale is 1. */
static bool dimLine(PICO9918_INST_ARG PICO9918_PIXEL_T* pixels, uint32_t count,
                    uint32_t outputLine)
{
  if (!(outputLine & 1) || !(TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED2) & PICO9918_R50_VSCANLINES))
    return false;

  uint32_t* pairs = (uint32_t*)pixels;
  for (uint32_t i = 0; i < count / 2; ++i) pairs[i] = PICO9918_PIXEL_PAIR_DIM(pairs[i]);
  return true;
}

/** \brief see the header. A repeat re-reads the host's buffer rather than re-rendering. */
PICO9918_DLLEXPORT
bool pico9918_frame_output_line(PICO9918_INST_ARG uint32_t outputLine,
                              pico9918_scanline_params_t* params, PICO9918_PIXEL_T* pixels)
{
  const uint32_t scale = pico9918_v_scale ? pico9918_v_scale : 1;
  bool           fresh = false;

  params->vVirtualPixels = pico9918_v_virtual;

  if (outputLine % scale == 0)
  {
    const uint16_t y = (uint16_t)(outputLine / scale);

    if (pico9918_frame_scanline(PICO9918_INST y, params, pixels) &&
        tms9918->config[PICO9918_CONF_DIAG] && PICO9918_HAS(tms9918, PICO9918_FEAT_OVERLAY))
      pico9918_diag_render(PICO9918_INST y, params->vVirtualPixels, pixels);

    fresh = true;
  }

  bool changed = dimLine(PICO9918_INST pixels, params->hVirtualPixels, outputLine) || fresh;

#if PICO9918_BUILD_RUNTIME_CHIP
  if (tms9918->chip == PICO9918_CHIP_F18A)
    changed |= pico9918_f18a_badge_render((uint16_t)outputLine,
                                          pico9918_frame_count_impl(PICO9918_INST_ONLY), pixels);
#endif

  return changed;
}
