/**
 * \file
 * \brief pico9918-core - Config semantics
 *
 * Copyright (c) 2021 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Portable half of the config block: the field descriptor table, the
 * validation / defaults / migration driver, the pending mirror refresh, and
 * the VDP-side apply. Host storage (flash), host detection (SCART, hardware
 * version) and host-side apply effects (VGA scanlines) live in the host.
 */

#include "impl/pico9918_priv.h"

#include <string.h>

enum
{
  CONFIG_CAPS = 0
#if PICO9918_V9938_BASE
                | PICO9918_CAP_V9938
#endif
#if PICO9918_V9958_BASE
                | PICO9918_CAP_V9958
#endif
#if PICO9918_SMS_BASE
                | PICO9918_CAP_SMS
#endif
#ifdef PICO_BUILD
                | PICO9918_CAP_REBOOT
#endif
};

/** \brief the base \p config asks for, or the TMS9918A where this build lacks it. Base N is capability bit N - 1 */
static uint8_t configBase(const uint8_t* config)
{
  const uint8_t base = config[PICO9918_CONF_VDP_BASE];
  return (base <= PICO9918_BASE_SMS && (((CONFIG_CAPS << 1) | 1) >> base & 1)) ? base : PICO9918_BASE_TMS9918;
}

const pico9918_config_field_t pico9918_config_fields[] = {
  {PICO9918_CONF_CRT_SCANLINES, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  {PICO9918_CONF_SCANLINE_SPRITES, 3, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  {PICO9918_CONF_CLOCK_PRESET_ID, 2, 0, PICO9918_CONF_PENDING_CLOCK_PRESET, 0x1000},
  {PICO9918_CONF_SCART_MODE, 3, 0, PICO9918_CONF_PENDING_SCART_MODE, 0x1200},
  {PICO9918_CONF_VDP_DEVICE, 3, 0, PICO9918_PENDING_MIRROR_NONE, 0x1101},
  {PICO9918_CONF_DISP_DRIVER_PREF, 2, 0, PICO9918_CONF_PENDING_DRIVER_PREF, 0x1200}, // 1.2.0
  {PICO9918_CONF_VGA_MODE, 0, 0, PICO9918_CONF_PENDING_VGA_MODE, 0x1200},            // 0=480p60 (only)
  {PICO9918_CONF_DIAG_REGISTERS, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  {PICO9918_CONF_DIAG_PERFORMANCE, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  {PICO9918_CONF_DIAG_PALETTE, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  {PICO9918_CONF_DIAG_ADDRESS, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x1000},
  // WARNING: VR58/59 lets a host write any byte >= 8, so shipped units may carry residue in byte 15.
  // migrateNewFields compares strictly, so the stamp must be the release that first CLAIMS the byte:
  // an earlier one leaves a unit already on that version unswept, booting on residue.
  {PICO9918_CONF_VDP_BASE, PICO9918_BASE_SMS, PICO9918_BASE_TMS9918, PICO9918_PENDING_MIRROR_NONE, 0x1300},
  {PICO9918_CONF_MDE1_MODE, 1, PICO9918_MDE1_DISABLED, PICO9918_PENDING_MIRROR_NONE, 0x2000},
  {PICO9918_CONF_F18A_MODE, 1, PICO9918_F18A_ALLOW, PICO9918_PENDING_MIRROR_NONE, 0x2000},
  {PICO9918_CONF_DIAG_CONFIG, 1, 0, PICO9918_PENDING_MIRROR_NONE, 0x2000},
  {PICO9918_CONF_HOST_MACHINE, PICO9918_HOST_CREATIVISION, PICO9918_HOST_UNKNOWN, PICO9918_PENDING_MIRROR_NONE, 0x2000},
};

const size_t pico9918_config_field_count = sizeof(pico9918_config_fields) / sizeof(pico9918_config_fields[0]);

void pico9918_config_refresh_pending_mirror(uint8_t config[PICO9918_CONFIG_BYTES], uint8_t state)
{
  config[PICO9918_CONF_PENDING_STATE] = state;
  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    if (pico9918_config_fields[i].pendingMirror == PICO9918_PENDING_MIRROR_NONE) continue;
    config[pico9918_config_fields[i].pendingMirror] = config[pico9918_config_fields[i].offset];
  }
}

void pico9918_config_pending_capture(const uint8_t config[PICO9918_CONFIG_BYTES], uint8_t* record)
{
  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    if (pico9918_config_fields[i].pendingMirror == PICO9918_PENDING_MIRROR_NONE) continue;
    record[pico9918_config_fields[i].pendingMirror - PICO9918_CONF_PENDING_STATE] =
      config[pico9918_config_fields[i].offset];
  }
}

void pico9918_config_pending_restore(uint8_t config[PICO9918_CONFIG_BYTES], const uint8_t* record)
{
  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    if (pico9918_config_fields[i].pendingMirror == PICO9918_PENDING_MIRROR_NONE) continue;
    config[pico9918_config_fields[i].offset] =
      record[pico9918_config_fields[i].pendingMirror - PICO9918_CONF_PENDING_STATE];
  }
}

PICO9918_INLINE_HOT uint16_t configStoredVersion(const uint8_t* config)
{
  return ((uint16_t)config[PICO9918_CONF_SW_VERSION] << 8) | config[PICO9918_CONF_SW_PATCH_VERSION];
}

/* This build's version in the packing the block stores, so one comparison serves both the
   stored version and the field table's introducedIn. */
#define CONFIG_RUNNING_VERSION (((uint16_t)PICO9918_BUILD_SW_VERSION << 8) | PICO9918_BUILD_SW_PATCH)

/* Board revision major 2 and up is the PRO tier, which is the RP2350 - see the encoding
   pico9918_config_validate() documents. */
static uint8_t configPicoModel(uint8_t hwVersion)
{
  return hwVersion >= 0x20 ? PICO9918_MODEL_RP2350 : PICO9918_MODEL_RP2040;
}

void pico9918_config_defaults(uint8_t config[PICO9918_CONFIG_BYTES])
{
  memset(config, 0, PICO9918_CONFIG_BYTES);

  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    config[pico9918_config_fields[i].offset] = pico9918_config_fields[i].defaultValue;
  }

  /* entry 0 stays zero; the rest carry the 0xf alpha the validator reads as "initialised" */
  for (int i = 1; i < 16; ++i)
  {
    uint16_t rgb                                      = 0xf000 | pico9918_default_palette(i);
    config[PICO9918_CONF_PALETTE_IDX_0 + (i * 2)]     = rgb >> 8;
    config[PICO9918_CONF_PALETTE_IDX_0 + (i * 2) + 1] = rgb & 0xff;
  }
}


/* defaults each field newer than the block, and each holding a value this build does not define */
static bool settleFields(uint8_t* config, uint16_t storedVer)
{
  bool changed = false;

  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    const pico9918_config_field_t* f = &pico9918_config_fields[i];

    if (f->introducedIn > storedVer || config[f->offset] > f->max)
    {
      changed |= config[f->offset] != f->defaultValue;
      config[f->offset] = f->defaultValue;
    }
  }
  return changed;
}

bool PICO9918_IN_FLASH_FUNC(pico9918_config_validate)(uint8_t config[PICO9918_CONFIG_BYTES], uint8_t hwVersion)
{
  const uint8_t picoModel = configPicoModel(hwVersion);
  uint16_t storedVer      = configStoredVersion(config);

  if (config[PICO9918_CONF_PALETTE_IDX_0] != 0x00 ||
      (config[PICO9918_CONF_PALETTE_IDX_0 + 2] & 0xf0) != 0xf0) // not initialised
  {
    pico9918_config_defaults(config);

    storedVer = 0; // a defaulted block stamps and saves like a version change
  }

  config[PICO9918_CONF_PICO_MODEL]    = picoModel;
  config[PICO9918_CONF_HW_VERSION]    = hwVersion;
  config[PICO9918_CONF_SW_PRERELEASE] = PICO9918_BUILD_SW_PRERELEASE;
#if PICO9918_V9938_BASE || PICO9918_SMS_BASE
  config[PICO9918_CONF_CAPS]       = CONFIG_CAPS;
  config[PICO9918_CONF_MDE1_PROBE] = 0;
#endif

  // the host persists all 256 bytes; clear command bytes read back from storage
  config[PICO9918_CONF_SAVE_FORCED]     = 0;
  config[PICO9918_CONF_PENDING_CANCEL]  = 0;
  config[PICO9918_CONF_PENDING_CONFIRM] = 0;
  config[PICO9918_CONF_SAVE_TO_FLASH]   = 0;
  config[PICO9918_CONF_RELOAD]          = 0;
  config[PICO9918_CONF_REBOOT]          = 0;

  const uint8_t storedBase       = config[PICO9918_CONF_VDP_BASE];
  config[PICO9918_CONF_VDP_BASE] = configBase(config);

  if (!settleFields(config, storedVer) && storedVer == CONFIG_RUNNING_VERSION &&
      config[PICO9918_CONF_VDP_BASE] == storedBase)
    return false;

  config[PICO9918_CONF_SW_VERSION]       = PICO9918_BUILD_SW_VERSION;
  config[PICO9918_CONF_SW_PATCH_VERSION] = PICO9918_BUILD_SW_PATCH;

  /* forced, not pending-split: a migration is not a display change the user chose */
  config[PICO9918_CONF_SAVE_FORCED] = 1;
  return true;
}

void pico9918_config_prepare_save(uint8_t config[PICO9918_CONFIG_BYTES], uint8_t hwVersion)
{
  config[PICO9918_CONF_PICO_MODEL]       = configPicoModel(hwVersion);
  config[PICO9918_CONF_HW_VERSION]       = hwVersion;
  config[PICO9918_CONF_SW_VERSION]       = PICO9918_BUILD_SW_VERSION;
  config[PICO9918_CONF_SW_PATCH_VERSION] = PICO9918_BUILD_SW_PATCH;
  config[PICO9918_CONF_SW_PRERELEASE]    = PICO9918_BUILD_SW_PRERELEASE;
#if PICO9918_V9938_BASE || PICO9918_SMS_BASE
  config[PICO9918_CONF_CAPS]       = CONFIG_CAPS;
  config[PICO9918_CONF_MDE1_PROBE] = 0;
#endif

  /* a command is a request to the run that made it, never a stored setting */
  config[PICO9918_CONF_SAVE_FORCED]     = 0;
  config[PICO9918_CONF_PENDING_CANCEL]  = 0;
  config[PICO9918_CONF_PENDING_CONFIRM] = 0;
  config[PICO9918_CONF_SAVE_TO_FLASH]   = 0;
  config[PICO9918_CONF_RELOAD]          = 0;

  /* the initialised marker: entry 0 always 0, the rest carrying alpha 0xf */
  config[PICO9918_CONF_PALETTE_IDX_0]     = 0;
  config[PICO9918_CONF_PALETTE_IDX_0 + 1] = 0;
  for (int i = 1; i < 16; ++i)
  {
    config[PICO9918_CONF_PALETTE_IDX_0 + (i * 2)] |= 0xf0;
  }
}

uint8_t* pico9918_config(PICO9918_INST_ONLY_ARG)
{
  return tms9918->config;
}

/* host config-applied hook - see the header for the contract, and pico9918.h for why only
   the storage differs between the two builds */
#if PICO9918_SINGLE_INSTANCE
static struct
{
  pico9918_config_applied_fn fn;
  void* userdata;
} configApplied;
#define CONFIG_APPLIED_CB configApplied
#else
#define CONFIG_APPLIED_CB tms9918->configApplied
#endif

void pico9918_config_set_applied_callback(PICO9918_INST_ARG pico9918_config_applied_fn cb, void* userdata)
{
  CONFIG_APPLIED_CB.fn       = cb;
  CONFIG_APPLIED_CB.userdata = userdata;
}

/* `tms9918` names the parameter in one build and the global instance in the other, so the
   callback is handed its instance either way */
static inline void configAppliedFire(PICO9918_INST_ONLY_ARG)
{
  if (CONFIG_APPLIED_CB.fn) CONFIG_APPLIED_CB.fn(tms9918, CONFIG_APPLIED_CB.userdata);
}

void pico9918_config_apply(PICO9918_INST_ONLY_ARG)
{
  /* the overlays are the personality's: panels nothing will draw are not a summary */
  tms9918->config[PICO9918_CONF_DIAG] =
    PICO9918_HAS(tms9918, PICO9918_FEAT_OVERLAY) &&
    (tms9918->config[PICO9918_CONF_DIAG_ADDRESS] || tms9918->config[PICO9918_CONF_DIAG_PALETTE] ||
     tms9918->config[PICO9918_CONF_DIAG_PERFORMANCE] || tms9918->config[PICO9918_CONF_DIAG_REGISTERS] ||
     tms9918->config[PICO9918_CONF_DIAG_CONFIG]);

  if (!PICO9918_HAS(tms9918, PICO9918_FEAT_CONFIG))
  {
    /* an F18A's registers, palette and render base are not a settings block's */
    tms9918->configVdpDirty = false;
    tms9918->vdpBase        = PICO9918_BASE_TMS9918;
    pico9918_active_base_impl(PICO9918_INST_ONLY);
  }
  else
  {
    if (tms9918->configVdpDirty)
    {
      tms9918->configVdpDirty = false;

      if (tms9918->config[PICO9918_CONF_CRT_SCANLINES])
        TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED2) |= PICO9918_R50_VSCANLINES;
      else
        TMS_REGISTER(tms9918, PICO9918_REG_ENHANCED2) &= (uint8_t)~PICO9918_R50_VSCANLINES;

      TMS_REGISTER(tms9918, PICO9918_REG_MAX_SCAN_SPRITES) = pico9918_scan_sprite_limit(tms9918);

#if PICO9918_V9938_BASE
      if (!PICO9918_V99X8_BASE(configBase(tms9918->config)))
#endif
      {
        for (int i = 0; i < 16; ++i)
        {
          uint16_t rgb = (tms9918->config[PICO9918_CONF_PALETTE_IDX_0 + (i * 2)] << 8) |
                         tms9918->config[PICO9918_CONF_PALETTE_IDX_0 + (i * 2) + 1];
          PICO9918_PRAM(tms9918)[i] = __builtin_bswap16(rgb);
        }
        tms9918->palDirty = 1;
      }
    }

#if PICO9918_V9938_BASE || PICO9918_SMS_BASE
    const uint8_t base = configBase(tms9918->config);

    /* TRAP: the configurator writes byte 15 unlocked, and switching then resets the registers it draws with */
    if (!PICO9918_UNLOCKED(tms9918) && base != tms9918->vdpBase)
    {
      tms9918->vdpBase    = base;
      tms9918->activeBase = base;

      /* TRAP: an unlock can land between the two. Not a critical section: boot runs this on core 0 */
      PICO9918_CROSS_CORE_FENCE();
      if (PICO9918_UNLOCKED(tms9918)) tms9918->activeBase = PICO9918_BASE_TMS9918;

#if PICO9918_V9938_BASE
      if (PICO9918_V99X8_BASE(base)) pico9918_v9938_reset(PICO9918_INST_ONLY);
#endif
#if PICO9918_SMS_BASE
      if (base == PICO9918_BASE_SMS) pico9918_sms_reset(PICO9918_INST_ONLY);
#endif
    }
#endif
  }

  /* last, so the host derives its effects from registers this call may just have seeded */
  configAppliedFire(PICO9918_INST_ONLY);
}

void pico9918_config_schedule_apply(PICO9918_INST_ARG bool applyVdpEffects)
{
  tms9918->configDirty = true;
  if (applyVdpEffects) tms9918->configVdpDirty = true;
}

void pico9918_config_apply_now(PICO9918_INST_ARG bool applyVdpEffects)
{
  if (applyVdpEffects) tms9918->configVdpDirty = true;
  pico9918_config_apply(PICO9918_INST_ONLY);

  /* the boundary must not apply the same block again */
  tms9918->configDirty = false;
}
