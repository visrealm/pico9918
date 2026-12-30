/*
 * Project: pico9918
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918
 */

#include "hardware/regs/addressmap.h"
#include "hardware/regs/rosc.h"

.syntax unified
.cpu cortex-m0plus
.thumb
.section .text

    ldr r0, =(ROSC_BASE + ROSC_DIV_VALUE_PASS + 1)
    uxth r1, r0
    bics r0, r1
    str r1, [r0, #ROSC_DIV_OFFSET]

#include "boot2_w25q080.S"
