/**
 * \file
 * \brief firmware entry point and the two cores' startup order
 *
 * Project: pico9918
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 */

#include "vga.h"
#include "vga-modes.h"

#include "pico9918_config.h"
#include "pico9918_frame.h"
#include "gpu/gpu.h"
#include "overlay/diag.h"

#include "clocks.h"
#include "config.h"
#include "display.h"
#include "flash.h"
#include "gpio.h"
#include "palette.h"
#include "renderer.h"
#include "temperature.h"
#include "xip.h"
#include "tms_bus.h"

#include "hardware/clocks.h"
#include "hardware/structs/psm.h"
#include "hardware/structs/watchdog.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

/** \brief GPU config-action callback: the GPU loop clears the requesting key and passes it here */
static void configActionCallback(pico9918_t* tms9918, uint8_t* config, uint8_t key, void* userdata)
{
  (void)userdata;

  switch (key)
  {
    case PICO9918_CONF_RELOAD:
      reloadStoredConfig(tms9918, NULL);
      break;

    case PICO9918_CONF_SAVE_TO_FLASH: // normal save: changed display fields go to pending
      saveConfigSplitPending(config);
      break;

    case PICO9918_CONF_SAVE_FORCED:     // factory reset: write everything to main, skip the pending split
    case PICO9918_CONF_PENDING_CONFIRM: // user accepted pending change: promote to main
      writeConfig(config);
      erasePendingDisplay();
      pico9918_config_refresh_pending_mirror(config, PICO9918_PENDING_STATE_CONFIRMED);
      break;

    case PICO9918_CONF_PENDING_CANCEL: // user cancelled: keep this run going, revert on next boot
      erasePendingDisplay();
      config[PICO9918_CONF_PENDING_STATE] = PICO9918_PENDING_STATE_CONFIRMED;
      break;

    case PICO9918_CONF_REBOOT:

      // TRAP: not watchdog_reboot(), which is in the flash a firmware update has just replaced
      hw_set_bits(&psm_hw->wdsel, PSM_WDSEL_BITS & ~(PSM_WDSEL_ROSC_BITS | PSM_WDSEL_XOSC_BITS));
      watchdog_hw->scratch[4] = 0;
      hw_set_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_TRIGGER_BITS);
      break;
  }
}

/** \brief core 1 entry: start the TMS bus interface, then wait for core 0 and run the VGA loop */
static void __in_flash_func(proc1Entry)(void)
{
  tmsBusInit();

  // Release /INT now that the TMS bus interface is ready.
#ifdef PICO9918_INT_ACTIVE_HIGH
  gpio_put_all(0);
#else
  gpio_put_all(GPIO_INT_MASK);
#endif

  paletteInitCore1();

  multicore_fifo_pop_blocking();
  vgaLoop();
}

/** \brief core 0 entry: bring up GPIO, clocks, config, renderer and video, then run the GPU loop */
int __in_flash_func(main)(void)
{
  // Keep /INT asserted while the firmware initializes.
#ifdef PICO9918_INT_ACTIVE_HIGH
  gpio_put_all(GPIO_INT_MASK);
#else
  gpio_put_all(0);
#endif
  gpio_set_dir_all_bits(GPIO_INT_MASK);
  gpio_set_function_masked(GPIO_CD_MASK | GPIO_CSR_MASK | GPIO_CSW_MASK | GPIO_MODE_MASK | GPIO_MODE1_MASK |
                             GPIO_INT_MASK | GPIO_RESET_MASK,
                           GPIO_FUNC_SIO);

  // Detect on core 0 before core 1 is launched (proc1 also reads it).
  (void)currentHwVersion();
  detectScartDongle();
  systemClockInit();

  pico9918_init();

  readConfig(pico9918_config());
  applyPendingDisplay(pico9918_config());

  // TRAP: the V9938 base must be set before the bus is up - its switch resets every register
  pico9918_config_apply_now(true);
  pico9918_config_schedule_apply(true);
  updateDispDriver();

  // LOAD-BEARING: the system clock must reach its configured preset before core 1
  // launches. tmsBusInit derives the host PIO divider from clk_sys, so a launch
  // ahead of this races the change and can pin the host bus to the wrong rate.
  systemClockApplyConfig();
  multicore_launch_core1(proc1Entry);

  vdpClocksInit();
  paletteInit();

  VgaInitParams params = {0};
#if PICO9918_ENABLE_SCART
  // PICO9918_CONF_DISP_DRIVER: 0=VGA, 1=NTSC, 2=PAL, 3=NTSC 240p, 4=PAL 288p (resolved by updateDispDriver).
  if (pico9918_config()[PICO9918_CONF_DISP_DRIVER] == 0)
  {
    params.params = vgaGetParams(VGA_640_480_60HZ);
  }
  else
  {
    params.params = vgaGetParams(RGBS_PAL_720_576i_50HZ + pico9918_config()[PICO9918_CONF_SCART_MODE]);
  }
#else
  params.params = vgaGetParams(DISPLAY_MODE);
#endif
  rendererConfigureVga(&params);

  vgaInit(params);

  /* the late config reload the frame module asks for when the display comes up
     after the startup diagnostics screen. Flash I/O, so it stays host-side. */
  pico9918_frame_set_config_reload_callback(requestConfigReload, NULL);

  initTemperature();

  pico9918_diag_init();

  /* LOAD-BEARING: pico9918_diag_init() clears every diag string, so these host-policy pushes
     must follow it. Board revision, firmware version, the timings PICO9918_CONF_DISP_DRIVER
     names and the clock the host chose are all things only the host knows. */
#if PICO_RP2350
  pico9918_diag_set_version_info("V2.0+", PICO9918_VERSION_SHORT);
#else
  pico9918_diag_set_version_info(currentHwVersion() == HWVer_0_3 ? "V0.3" : "V1.0+", PICO9918_VERSION_SHORT);
#endif

  {
    static const char* outputValues[] = {"480P ", "480I ", "576I ", "240P ", "288P "};
    static const char* outputUnits[]  = {"@60", "@60", "@50", "@60", "@50"};
    uint8_t driver                    = pico9918_config()[PICO9918_CONF_DISP_DRIVER];
    if (driver > 4) driver = 0;
    pico9918_diag_set_output_name(outputValues[driver], outputUnits[driver]);
  }

  pico9918_diag_set_clock_hz((float)clock_get_hz(clk_sys));

  multicore_fifo_push_blocking(0);

  pico9918_gpu_init();
  pico9918_gpu_set_flash_callback(flashSector, NULL);
  pico9918_gpu_set_config_save_callback(configActionCallback, NULL);

  pico9918_gpu_loop();

  return 0;
}
