/**
 * \file
 * \brief flash-backed configuration storage and the display-change confirmation flow
 *
 * Project: pico9918
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 */

#include "impl/pico9918_priv.h"

#include "gpio.h"
#include "vga.h"
#include "config.h"

#include "hardware/flash.h"
#include "hardware/gpio.h"

#include "pico/time.h"

#include "xip.h"

#include <string.h>

/* VdpDevice is host policy (pin behaviour), so the library's field table carries
   only byte 12's range as literals. Keep the two in step. */
_Static_assert(VDP_DEVICE_COUNT - 1 == 3,
               "VdpDevice range changed - update PICO9918_CONF_VDP_DEVICE in pico9918_config_fields[]");
_Static_assert(VDP_TMS9918A == 0,
               "VdpDevice default changed - update PICO9918_CONF_VDP_DEVICE in pico9918_config_fields[]");

static Pico9918HardwareVersion hwVersion = HWVer_1_x;
static bool hwVersionDetected            = false;

/** \brief detect the hardware version (v0.3 vs v0.4+) */
static Pico9918HardwareVersion detectHardwareVersion(void)
{
  Pico9918HardwareVersion version = HWVer_1_x;

#if PICO_RP2350
  version = HWVer_2_x;
#elif PICO_RP2040
  // check if RESET pin is being driven externally (on v0.4+, it is, on v0.3 it isn't since it's CPUCL)
  gpio_pull_down(GPIO_RESET);
  sleep_ms(1);
  if (!gpio_get(GPIO_RESET)) // following pull... ok
  {
    gpio_pull_up(GPIO_RESET);
    sleep_ms(1);
    if (gpio_get(GPIO_RESET)) // still following pull... must be v0.3
    {
      version = HWVer_0_3;
    }
  }
#endif

  return version;
}

/** \brief cached board revision; the first call detects it, driving GPIO_RESET */
Pico9918HardwareVersion currentHwVersion(void)
{
  if (!hwVersionDetected)
  {
    hwVersion         = detectHardwareVersion();
    hwVersionDetected = true;
  }
  return hwVersion;
}

static bool scartConnected = false;

/** \brief probe for a SCART dongle, which bridges hsync and vsync through 1k */
bool __in_flash_func(detectScartDongle)(void)
{
#if PICO9918_ENABLE_SCART
  const uint syncMask  = 0x03 << VGA_SYNC_PINS_START; // GPIO 0 and 1
  const uint driveMask = 0x01 << VGA_SYNC_PINS_START; // GPIO 0

  gpio_init_mask(syncMask);
  gpio_set_drive_strength(VGA_SYNC_PINS_START, GPIO_DRIVE_STRENGTH_12MA);
  gpio_set_dir_masked(syncMask, driveMask); // GPIO 0 output, GPIO 1 input
  gpio_pull_down(VGA_SYNC_PINS_START + 1);

  gpio_set_mask(driveMask);
  sleep_ms(1);
  scartConnected = gpio_get(VGA_SYNC_PINS_START + 1);

  gpio_clr_mask(driveMask);
  gpio_set_drive_strength(VGA_SYNC_PINS_START, GPIO_DRIVE_STRENGTH_4MA);
  gpio_disable_pulls(VGA_SYNC_PINS_START + 1);
  gpio_set_dir_masked(syncMask, 0); // both inputs
  // PIO will re-claim these pins during vgaInit()
#endif
  return scartConnected;
}

/** \brief true if a SCART dongle was detected at boot */
bool isScartConnected(void)
{
  return scartConnected;
}

/** \brief derive PICO9918_CONF_DISP_DRIVER from PICO9918_CONF_DISP_DRIVER_PREF and dongle detection */
void updateDispDriver(void)
{
  uint8_t pref                      = tms9918->config[PICO9918_CONF_DISP_DRIVER_PREF];
  bool useScart                     = (pref == 2) || (pref == 0 && isScartConnected());
  uint8_t scartMode                 = tms9918->config[PICO9918_CONF_SCART_MODE];
  tms9918->config[PICO9918_CONF_DISP_DRIVER] = useScart ? (2 - (scartMode & 1)) + (scartMode & 2) : 0;
}

/** \brief the frame module's late-config-reload hook - see the header
 *  \note  a wrapper rather than registering readConfig directly, because the hook takes
 *         no argument: the block it reloads into is always the live one, and the
 *         library already knows where that is
 */
void __in_flash_func(reloadStoredConfig)(pico9918_t* tms9918, void* userdata)
{
  (void)userdata;
  PendingDisplay p;
  readPendingDisplay(&p);
  readConfig(tms9918->config);
  if (p.state != PICO9918_PENDING_STATE_CONFIRMED) pico9918_config_pending_restore(tms9918->config, (const uint8_t*)&p);
  pico9918_config_refresh_pending_mirror(tms9918->config, p.state);
}

void requestConfigReload(pico9918_t* tms9918, void* userdata)
{
  (void)userdata;
  tms9918->config[PICO9918_CONF_RELOAD] = 1;
}

#define CONFIG_FLASH_OFFSET (0x200000 - 0x1000) ///< in the top 4kB of a 2MB flash
#define CONFIG_FLASH_ADDR   (uint8_t*)(XIP_BASE + CONFIG_FLASH_OFFSET)

/** \brief the 4 KB sector immediately below the main config block */
#define PENDING_FLASH_OFFSET (CONFIG_FLASH_OFFSET - 0x1000)
#define PENDING_FLASH_ADDR   (uint8_t*)(XIP_BASE + PENDING_FLASH_OFFSET)

/** \brief programmed to 0 over a PENDING record to arm it, since arming at boot cannot wait for an erase */
#define PENDING_ARMED_MARK ((PENDING_FLASH_ADDR)[sizeof(PendingDisplay)])

static uint8_t pendingBannerState = PENDING_BANNER_NONE;

/* flash_range_program takes whole 256-byte pages, so a record is staged in one, the rest
   left at the erased value. Static rather than a local: core 0's stack is small, main
   holds most of it for the run, and the bus IRQs push onto the same stack. */
static uint8_t pendingPage[FLASH_PAGE_SIZE];

/** \brief true if the boot clock should be the SCART preset; the pending block wins */
bool __in_flash_func(shouldUseScartClock)(void)
{
  const uint8_t* pendingFlash = PENDING_FLASH_ADDR;
  uint8_t pendingState        = pendingFlash[0];
  if (pendingState == PICO9918_PENDING_STATE_PENDING || pendingState == PICO9918_PENDING_STATE_ARMED)
  {
    uint8_t pref = pendingFlash[PICO9918_CONF_PENDING_DRIVER_PREF - PICO9918_CONF_PENDING_STATE];
    if (pref == 1) return false;
    if (pref == 2) return true;
    // AUTO or invalid: fall through
  }

  const uint8_t* mainFlash = CONFIG_FLASH_ADDR;
  uint8_t pref             = mainFlash[PICO9918_CONF_DISP_DRIVER_PREF];
  if (pref == 1) return false;
  if (pref == 2) return true;
  return isScartConnected();
}

/** \brief read the pending block; an erased or unrecognised state reads as CONFIRMED */
void readPendingDisplay(PendingDisplay* p)
{
  memcpy(p, PENDING_FLASH_ADDR, sizeof(*p));

  if (p->state == PICO9918_PENDING_STATE_PENDING && PENDING_ARMED_MARK == 0) p->state = PICO9918_PENDING_STATE_ARMED;

  if (p->state != PICO9918_PENDING_STATE_PENDING && p->state != PICO9918_PENDING_STATE_ARMED)
  {
    p->state = PICO9918_PENDING_STATE_CONFIRMED;
  }
}

/** \brief erase and rewrite the pending block, verifying and retrying */
bool writePendingDisplay(const PendingDisplay* p)
{
  flash_range_erase(PENDING_FLASH_OFFSET, 0x1000);

  memset(pendingPage, 0xff, sizeof(pendingPage));
  memcpy(pendingPage, p, sizeof(*p));

  int attempts = 5;
  while (attempts--)
  {
    flash_range_program(PENDING_FLASH_OFFSET, pendingPage, sizeof(pendingPage));

    if (memcmp(PENDING_FLASH_ADDR, p, sizeof(*p)) == 0) return true;
  }
  return false;
}

/** \brief erase the pending block and clear the banner */
bool erasePendingDisplay(void)
{
  flash_range_erase(PENDING_FLASH_OFFSET, 0x1000);
  pendingBannerState = PENDING_BANNER_NONE;
  return true;
}

/** \brief current OSD banner state */
uint8_t pendingDisplayBanner(void)
{
  return pendingBannerState;
}

/** \brief advance the pending state machine: PENDING applies and arms, ARMED reverts and erases */
void __in_flash_func(applyPendingDisplay)(uint8_t config[PICO9918_CONFIG_BYTES])
{
  PendingDisplay p;
  readPendingDisplay(&p);

  if (p.state == PICO9918_PENDING_STATE_PENDING)
  {
    pico9918_config_pending_restore(config, (const uint8_t*)&p);

    memset(pendingPage, 0xff, sizeof(pendingPage));
    pendingPage[sizeof(p)] = 0;
    for (int attempts = 5; attempts-- && PENDING_ARMED_MARK != 0;)
    {
      flash_range_program(PENDING_FLASH_OFFSET, pendingPage, sizeof(pendingPage));
    }

    pendingBannerState = PENDING_BANNER_AWAIT_OK;
    pico9918_config_refresh_pending_mirror(config, PICO9918_PENDING_STATE_ARMED);
  }
  else if (p.state == PICO9918_PENDING_STATE_ARMED)
  {
    config[PICO9918_CONF_PENDING_CANCEL] = 1;
    pendingBannerState = PENDING_BANNER_NONE;
    pico9918_config_refresh_pending_mirror(config, PICO9918_PENDING_STATE_CONFIRMED);
  }
  else
  {
    pendingBannerState = PENDING_BANNER_NONE;
    pico9918_config_refresh_pending_mirror(config, PICO9918_PENDING_STATE_CONFIRMED);
  }
}

/** \brief read the configuration from flash, validating, defaulting and migrating it */
void readConfig(uint8_t config[PICO9918_CONFIG_BYTES])
{
  memcpy(config, CONFIG_FLASH_ADDR, PICO9918_CONFIG_BYTES);

  // validation, defaults, migration and the identity stamp; SAVE_FORCED asks for the save
  pico9918_config_validate(config, currentHwVersion());

  pico9918_config_schedule_apply(PICO9918_INST true);
}

/** \brief erase and rewrite the whole config sector, verifying and retrying
 *
 * noinline: a sector erase and program is milliseconds, so a copy folded into each
 * caller buys nothing and costs the space twice over.
 */
bool __attribute__((noinline)) writeConfig(uint8_t config[PICO9918_CONFIG_BYTES])
{
  flash_range_erase(CONFIG_FLASH_OFFSET, 0x1000);

  // identity bytes and the marker readConfig() reads back as "initialised"
  pico9918_config_prepare_save(config, currentHwVersion());

  bool success = false;

  int attempts = 5;
  while (attempts--)
  {
    flash_range_program(CONFIG_FLASH_OFFSET, config, PICO9918_CONFIG_BYTES);

    if (memcmp(CONFIG_FLASH_ADDR, config, PICO9918_CONFIG_BYTES) == 0)
    {
      success = true;
      break;
    }
  }

  return success;
}

/** \brief PICO9918_CONF_SAVE_TO_FLASH handler: changed tracked fields go to the pending block,
 *         the main config keeps its last-confirmed values
 */
bool saveConfigSplitPending(uint8_t config[PICO9918_CONFIG_BYTES])
{
  const uint8_t* flashConfig = CONFIG_FLASH_ADDR;
  bool anyTrackedChanged     = false;

  for (size_t i = 0; i < pico9918_config_field_count; ++i)
  {
    if (pico9918_config_fields[i].pendingMirror == PICO9918_PENDING_MIRROR_NONE) continue;
    uint8_t off = pico9918_config_fields[i].offset;
    if (config[off] != flashConfig[off])
    {
      anyTrackedChanged = true;
      break;
    }
  }

  bool ok = true;
  // doubles as scratch for the user-chosen values across the writeConfig() call
  PendingDisplay p = {.state = PICO9918_PENDING_STATE_PENDING};
  pico9918_config_pending_capture(config, (uint8_t*)&p);

  if (anyTrackedChanged)
  {
    // pending block first: power loss between writes still reverts cleanly
    ok = writePendingDisplay(&p);

    // revert tracked fields to last-confirmed; clamp out-of-range flash bytes
    // so an uninitialised block can't invalidate the main config
    for (size_t i = 0; i < pico9918_config_field_count; ++i)
    {
      if (pico9918_config_fields[i].pendingMirror == PICO9918_PENDING_MIRROR_NONE) continue;
      uint8_t off  = pico9918_config_fields[i].offset;
      uint8_t last = flashConfig[off];
      config[off]  = (last > pico9918_config_fields[i].max) ? pico9918_config_fields[i].defaultValue : last;
    }
  }

  ok = writeConfig(config) && ok;

  if (anyTrackedChanged)
  {
    // restore user values for the running firmware, then refresh the mirror
    pico9918_config_pending_restore(config, (const uint8_t*)&p);
    pico9918_config_refresh_pending_mirror(config, PICO9918_PENDING_STATE_PENDING);
    pendingBannerState = PENDING_BANNER_AWAIT_PC; // power cycle to test
  }

  return ok;
}
