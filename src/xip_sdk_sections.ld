/*
 * Project: pico9918
 *
 * Copyright (c) 2024 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 *
 */

/*
 * Additive linker script fragment: redirects specific, individually-vetted
 * Pico SDK library functions into flash (XIP) instead of RAM. These are
 * vendored SDK source we don't edit, so the __in_flash_func() attribute in
 * xip.h isn't an option - instead this relies on -ffunction-sections
 * already being enabled for the build (confirmed via objdump: each
 * function compiles to its own .text.<name> section), letting these exact
 * names be redirected here without touching the installed SDK.
 *
 * Unlike xip_sections.ld, there's no macro gating these (the SDK source
 * has no knowledge of PICO9918_COLD_IN_FLASH), so this whole file is only
 * linked in when the option is on - see src/CMakeLists.txt. SUBALIGN(8)
 * keeps each redirected XIP function 8-byte aligned.
 *
 * Each entry must satisfy the same rule as everything in xip.h: finishes
 * running strictly before pico9918_gpu_loop() starts, and is never reached again.
 *
 *   set_sys_clock_pll / clock_configure_undivided / pll_init: only called
 *   from main.c's cold clock bring-up (set_sys_clock_pll's two call sites,
 *   both in main()) or the SDK's own pre-main() runtime_init_clocks() -
 *   never from the clocks resus IRQ handler, which is dead code here (we
 *   never call clocks_enable_resus()).
 *
 *   runtime_init_clocks: the SDK's own pre-main() hardware init hook (run
 *   once from crt0, via the runtime init table - never called again). Runs
 *   no earlier than main()'s own cold code already does, so it's executing
 *   via XIP under exactly the same conditions we've already proven work.
 *
 *   pio_sm_init / pio_add_program / pio_sm_set_consecutive_pindirs: every
 *   call site (initClock/tmsPioInit in main.c, vgaInitSync/vgaInitRgb in
 *   vga.c) is already cold-marked.
 *
 *   multicore_launch_core1_raw: only called from multicore_launch_core1(),
 *   itself only called once from main().
 *
 *   runtime_init, runtime_run_initializers, runtime_init_* and
 *   first_per_core_initializer: the init table's runners and the rest of
 *   the SDK's pre-main() hooks, run once each from the runtime init table like
 *   runtime_init_clocks above (the per-core ones again on core 1 at launch,
 *   still before pico9918_gpu_loop()). A flash-resident SDK build runs every
 *   one of them from flash, so none touches what XIP needs.
 *
 *   core1_wrapper / runtime_run_per_core_initializers: core 1's start-up
 *   shim and its init table runner, run once at launch from main(). The
 *   wrapper then calls proc1Entry, which is already in flash and never
 *   returns.
 *
 *   spin_locks_reset / lock_init / next_striped_spin_lock_num /
 *   spinlock_set_extexclall / rom_func_lookup / rom_data_lookup /
 *   __aeabi_float_init / __aeabi_double_init: called only from those hooks
 *   or the init table. The flash routines inline their ROM lookups, so the
 *   two lookup functions have no caller once main() is running.
 *
 *   watchdog_reboot: the exception to the rule above. configActionCallback()
 *   calls it from pico9918_gpu_loop(), on the core that does every flash
 *   write, so XIP is always up when it runs, and it never returns to care.
 *
 *   The call graph behind the rest of this list was traced from the linked ELF of both
 *   boards: nothing reachable from pico9918_gpu_loop(), an IRQ handler or
 *   any address-taken function reaches an entry below.
 */

SECTIONS
{
    .flashcode_sdk : SUBALIGN(8) {
        . = ALIGN(8);
        *(.text.set_sys_clock_pll)
        *(.text.clock_configure_undivided)
        *(.text.pll_init)
        *(.text.runtime_init_clocks)
        *(.text.pio_sm_init)
        *(.text.pio_add_program)
        *(.text.pio_sm_set_consecutive_pindirs)
        *(.text.multicore_launch_core1_raw)
        *(.text.runtime_init)
        *(.text.runtime_run_initializers)
        *(.text.runtime_run_per_core_initializers)
        *(.text.core1_wrapper)
        *(.text.runtime_init_early_resets)
        *(.text.runtime_init_post_clock_resets)
        *(.text.runtime_init_usb_power_down)
        *(.text.runtime_init_rp2040_gpio_ie_disable)
        *(.text.runtime_init_install_ram_vector_table)
        *(.text.runtime_init_spin_locks_reset)
        *(.text.runtime_init_boot_locks_reset)
        *(.text.runtime_init_bootrom_reset)
        *(.text.runtime_init_bootrom_locking_enable)
        *(.text.runtime_init_mutex)
        *(.text.runtime_init_per_core_irq_priorities)
        *(.text.runtime_init_per_core_enable_coprocessors)
        *(.text.runtime_init_per_core_bootrom_reset)
        *(.text.first_per_core_initializer)
        *(.text.spin_locks_reset)
        *(.text.spinlock_set_extexclall)
        *(.text.lock_init)
        *(.text.next_striped_spin_lock_num)
        *(.text.rom_func_lookup)
        *(.text.rom_data_lookup)
        *(.text.__aeabi_float_init)
        *(.text.__aeabi_double_init)
        *(.text.watchdog_reboot)
        . = ALIGN(8);
    }
}
INSERT AFTER .rodata;
