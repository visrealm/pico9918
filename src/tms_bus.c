/**
 * \file
 * \brief TMS9918A host bus interface - PIO state machines and their IRQ handlers
 *
 * Project: pico9918
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 */

#include "tms_bus.h"

#include "config.h"
#include "gpio.h"
#include "renderer.h"
#include "overlay/splash.h"
#include "tms9918.pio.h"
#include "impl/pico9918_priv.h"
#include "xip.h"

#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

#define TMS_PIO_HZ 252000000.0f

/* TMS_PIO, the two IRQs, the state-machine indices and the three tier-1 ops come
   from pico9918HostOps.h, which the library's platform dispatch header pulls in -
   so the ops expand inside the library TUs that need them as well as here. */

/** \brief publish the status and read-ahead bytes, for the paths that can afford a call */
static void __attribute__((noinline)) __not_in_flash_func(updateTmsReadAhead)(void)
{
  PICO9918_HOST_STATUS_VISIBLE();
}

/** \brief  a status read finished: apply the clear-on-read side effects and release /INT
 *
 * TRAP: noinline. Inlined, its registers are saved on every data read as well.
 */
static void __attribute__((noinline)) __not_in_flash_func(tmsStatusRead)(uint8_t status)
{
  /* TRAP: this runs inside the strobe. /INT released there can lift /CSR, and tmsRead lets go of the bus */
  if (pico9918_frame_int_impl())
    while (!gpio_get(GPIO_CSR)) tight_loop_contents();

  pico9918_status_read_reconcile_impl(TMS_REGISTER(tms9918, 0x0F) & 0x0F, status);
  updateTmsReadAhead();
}

/** \brief  a host read finished: advance the read-ahead on a data read, or apply the
 *          clear-on-read side effects and release /INT on a status read
 */
static void __not_in_flash_func(tmsReadIrqHandler)(void)
{
  uint32_t readVal = TMS_PIO->rxf[tmsReadSm];

  if (readVal & (1u << (GPIO_MODE - GPIO_CD7 + 8)))
  {
    tmsStatusRead((uint8_t)readVal);
  }
  else
  {
    pico9918_read_ahead_data_impl();
  }
}

/** \brief  a host write finished: MODE comes from the pin state latched at the /CSW
 *          falling edge, the data byte from the state at the rising edge
 */
static void __not_in_flash_func(tmsWriteIrqHandler)(void)
{
  uint32_t writeVal = TMS_PIO->rxf[tmsWriteSm];
  uint8_t dataVal   = writeVal & 0xff;
  writeVal >>= (GPIO_MODE - GPIO_CD7) + 16;

#if PICO9918_V9938_BASE
  /* TRAP: bit 1 is GROMCLK on v0.3, so ports 2 and 3 must stay behind PICO9918_CONF_MDE1_MODE */
  pico9918_write_port_impl(writeVal & 0x03, dataVal);
#else
  if (writeVal & 0x01)
  {
    pico9918_write_addr_impl(dataVal);
  }
  else
  {
    pico9918_write_data_impl(dataVal);
  }
#endif

  PICO9918_HOST_STATUS_VISIBLE();
}

/** \brief host reset: reset the VDP, reload the config and re-arm the bus from scratch */
static void __not_in_flash_func(gpioIrqHandler)(void)
{
  gpio_acknowledge_irq(GPIO_RESET, GPIO_IRQ_EDGE_FALL);
  PICO9918_HOST_ENTER_CRITICAL();

  pico9918_reset();

  /* TRAP: never reloadStoredConfig here - core 0 may be mid flash write, and this core
     touching flash then hangs it for good */
  requestConfigReload(tms9918, NULL);

  irq_clear(TMS_WRITE_IRQ);
  irq_clear(TMS_READ_IRQ);
  pio_sm_clear_fifos(TMS_PIO, tmsReadSm);
  pio_sm_clear_fifos(TMS_PIO, tmsWriteSm);

  pico9918_frame_reset_int_impl(); // SR0 = 0, INT clear, doneInt = TRUE
  updateTmsReadAhead();

  PICO9918_HOST_SET_INT(pico9918_frame_int_impl());
  PICO9918_HOST_EXIT_CRITICAL();
}

/** \brief start the read and write state machines and hook up their IRQ handlers */
void __in_flash_func(tmsBusInit)(void)
{
  /* LOAD-BEARING: both host IRQs stay at one priority. Equal priority never preempts,
     on either core, and that is the whole of what makes these two handlers mutually
     atomic: a read taken inside a write, between the data store and the read-ahead
     refill below it, would have its refill overwritten by the write's stale one. */
  irq_set_exclusive_handler(TMS_WRITE_IRQ, tmsWriteIrqHandler);
  irq_set_enabled(TMS_WRITE_IRQ, true);

  irq_set_exclusive_handler(TMS_READ_IRQ, tmsReadIrqHandler);
  irq_set_enabled(TMS_READ_IRQ, true);

  uint tmsWriteProgram         = pio_add_program(TMS_PIO, &tmsWrite_program);
  pio_sm_config writePioConfig = tmsWrite_program_get_default_config(tmsWriteProgram);
  sm_config_set_in_pins(&writePioConfig, GPIO_CD7);
  sm_config_set_in_shift(&writePioConfig, false, true, 32);
  sm_config_set_jmp_pin(&writePioConfig, GPIO_CSW);
  sm_config_set_clkdiv(&writePioConfig, (float)clock_get_hz(clk_sys) / TMS_PIO_HZ);
  pio_sm_init(TMS_PIO, tmsWriteSm, tmsWriteProgram, &writePioConfig);
  pio_sm_set_enabled(TMS_PIO, tmsWriteSm, true);
  pio_set_irq0_source_enabled(TMS_PIO, pis_sm0_rx_fifo_not_empty, true);

  for (uint i = 0; i < 8; ++i) pio_gpio_init(TMS_PIO, GPIO_CD7 + i);

  uint tmsPresentProgram         = pio_add_program(TMS_PIO, &tmsPresent_program);
  pio_sm_config presentPioConfig = tmsPresent_program_get_default_config(tmsPresentProgram);
  sm_config_set_jmp_pin(&presentPioConfig, GPIO_MODE);

  /* TRAP: tmsPresent shifts left, so the one bit it tests is in_base + 31 */
  sm_config_set_in_pins(&presentPioConfig, GPIO_CSR + 1);
  sm_config_set_out_pins(&presentPioConfig, GPIO_CD7, 8);
  sm_config_set_out_shift(&presentPioConfig, false, false, 32);
  sm_config_set_clkdiv(&presentPioConfig, (float)clock_get_hz(clk_sys) / TMS_PIO_HZ);
  pio_sm_init(TMS_PIO, tmsPresentSm, tmsPresentProgram, &presentPioConfig);
  pio_sm_put(TMS_PIO, tmsPresentSm, 0);
  pio_sm_exec(TMS_PIO, tmsPresentSm, pio_encode_pull(false, true));
  pio_sm_exec(TMS_PIO, tmsPresentSm, pio_encode_mov(pio_x, pio_osr));
  pio_sm_set_enabled(TMS_PIO, tmsPresentSm, true);

  uint tmsReadProgram         = pio_add_program(TMS_PIO, &tmsRead_program);
  pio_sm_config readPioConfig = tmsRead_program_get_default_config(tmsReadProgram);
  sm_config_set_jmp_pin(&readPioConfig, GPIO_CSR);
  sm_config_set_in_pins(&readPioConfig, GPIO_CD7);
  sm_config_set_out_pins(&readPioConfig, GPIO_CD7, 8);
  sm_config_set_in_shift(&readPioConfig, false, true, 24);
  sm_config_set_out_shift(&readPioConfig, true, false, 32);
  sm_config_set_clkdiv(&readPioConfig, (float)clock_get_hz(clk_sys) / TMS_PIO_HZ);
  pio_sm_init(TMS_PIO, tmsReadSm, tmsReadProgram + tmsRead_offset_start, &readPioConfig);
  pio_sm_set_enabled(TMS_PIO, tmsReadSm, true);
  pio_set_irq1_source_enabled(TMS_PIO, pis_sm1_rx_fifo_not_empty, true);

  Pico9918HardwareVersion hwVersion = currentHwVersion();
  if (hwVersion != HWVer_0_3)
  {
    irq_set_exclusive_handler(IO_IRQ_BANK0, gpioIrqHandler);
    gpio_set_irq_enabled(GPIO_RESET, GPIO_IRQ_EDGE_FALL, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
  }
}
