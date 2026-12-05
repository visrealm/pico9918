/**
 * \file
 * \brief persisted configuration: flash layout, defaults and the display-change confirmation flow
 *
 * Project: pico9918
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The config byte layout (the PICO9918_CONF_* indices and PICO9918_CONFIG_BYTES) is owned by the
   library, which is what makes byte 15 - the render base - a single
   declaration rather than two that must agree. See
   core/src/pico9918_config.h */
#include "pico9918_config.h"

/** \brief board revision, as stored in PICO9918_CONF_HW_VERSION */
typedef enum
{
  HWVer_0_3 = 0x03,
  HWVer_1_x = 0x10,
  HWVer_2_x = 0x20,
} Pico9918HardwareVersion;

/** \brief which host clocks to drive, as stored in PICO9918_CONF_VDP_DEVICE */
typedef enum
{
  VDP_TMS9918A = 0, ///< GROMCLK + CPUCLK (default)
  VDP_TMS992xA = 1, ///< GROMCLK only
  VDP_TMS9118  = 2, ///< CPUCLK only (on pin 38)
  VDP_TMS912x  = 3, ///< CPUCLK on GROMCLK pin (pin 37)
  VDP_DEVICE_COUNT
} VdpDevice;

/** \brief cached board revision; the first call detects it, driving GPIO_RESET */
Pico9918HardwareVersion currentHwVersion(void);

/** \brief probe for a SCART dongle, which bridges hsync (GPIO 0) and vsync (GPIO 1)
 *  \note  must run before vgaInit() claims those pins
 */
bool detectScartDongle(void);

/** \brief true if a SCART dongle was detected at boot */
bool isScartConnected(void);

/** \brief derive PICO9918_CONF_DISP_DRIVER (0=VGA, 1=NTSC, 2=PAL, 3=NTSC 240p, 4=PAL 288p) from PICO9918_CONF_DISP_DRIVER_PREF
 *         (0=AUTO, 1=VGA, 2=SCART) and dongle detection
 */
void updateDispDriver(void);

/** \brief true if the boot clock should be the SCART 270 MHz preset
 *  \note  call after detectScartDongle() and before readConfig(); it reads flash
 *         directly, and a pending display change outranks the stored config
 */
bool shouldUseScartClock(void);

/** \brief read the configuration from flash, resetting to defaults if it fails
 *         validation and defaulting fields introduced since the stored version
 */
void readConfig(uint8_t config[PICO9918_CONFIG_BYTES]);

/** \brief erase and rewrite the whole config sector, verifying and retrying */
bool writeConfig(uint8_t config[PICO9918_CONFIG_BYTES]);

/** \brief PICO9918_CONF_SAVE_TO_FLASH handler: changed display fields go to the pending block,
 *         the main config keeps its last-confirmed values
 */
bool saveConfigSplitPending(uint8_t config[PICO9918_CONFIG_BYTES]);

/** \brief re-read the stored block after a host reset, or once the display is finally
 *         enabled after the startup diagnostics screen, keeping any pending display change
 *  \note  runs on core 0 for PICO9918_CONF_RELOAD; it is flash I/O, so it cannot expand
 *         into a library TU
 */
void reloadStoredConfig(pico9918_t* tms9918, void* userdata);

/** \brief ask core 0 for reloadStoredConfig(); safe from core 1 while core 0 writes flash */
void requestConfigReload(pico9918_t* tms9918, void* userdata);

/** \brief the 16-byte pending flash slot, holding the display-change confirmation
 *         state in a 4 KB block of its own; reserved[] must be zero
 *  \note  state and values[] are the library's pending record, so a tracked field's
 *         slot is where the mirror band puts it - the configurator writes this slot
 *         too. See PICO9918_PENDING_RECORD_BYTES
 */
typedef struct
{
  uint8_t state; ///< PICO9918_PENDING_STATE_*
  uint8_t values[PICO9918_PENDING_RECORD_BYTES - 1];
  uint8_t reserved[16 - PICO9918_PENDING_RECORD_BYTES];
} PendingDisplay;

_Static_assert(sizeof(PendingDisplay) == 16, "PendingDisplay must match the 16-byte flash slot - adjust reserved[]");

/** \brief read the pending block; an erased or unrecognised state reads as CONFIRMED */
void readPendingDisplay(PendingDisplay* p);

/** \brief erase and rewrite the pending block, verifying and retrying */
bool writePendingDisplay(const PendingDisplay* p);

/** \brief erase the pending block and clear the banner */
bool erasePendingDisplay(void);

/** \brief advance the pending state machine, after readConfig(): PENDING applies to
 *         \p config and becomes ARMED, ARMED reverts and erases
 */
void applyPendingDisplay(uint8_t config[PICO9918_CONFIG_BYTES]);

#define PENDING_BANNER_NONE     0 ///< no banner
#define PENDING_BANNER_AWAIT_PC 1 ///< saved pending; awaiting a power cycle to test it
#define PENDING_BANNER_AWAIT_OK 2 ///< booted with pending; awaiting confirmation in the configurator
/** \brief current OSD banner state, one of PENDING_BANNER_* */
uint8_t pendingDisplayBanner(void);
