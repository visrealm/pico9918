/**
 * \file
 * \brief pico9918-core - the SMS base's registers and state
 *
 * Copyright (c) 2027 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Only a PICO9918_SMS_BASE build has any of this. The SMS VDP answers while the base is
 * selected and the F18A is locked.
 */

#pragma once

#if PICO9918_SMS_BASE

#include <stdint.h>

#define PICO9918_SMS_REG_HSCROLL 8
#define PICO9918_SMS_REG_VSCROLL 9
#define PICO9918_SMS_REG_LINE    10
#define PICO9918_SMS_R0_VLOCK    0x80 /**< columns 24-31 do not scroll vertically */
#define PICO9918_SMS_R0_HLOCK    0x40 /**< lines 0-15 do not scroll horizontally */
#define PICO9918_SMS_R0_LEFT     0x20 /**< the leftmost eight pixels show the backdrop */
#define PICO9918_SMS_R0_EC       0x08 /**< sprites move left eight pixels */
#define PICO9918_SMS_R0_M4       0x04 /**< Mode 4 */
#define PICO9918_SMS_R0_M2       0x02 /**< lets M1 and M3 pick 224 and 240 lines */

/** \brief what the SMS base latches as a line or a frame starts */
typedef struct
{
  uint8_t hscroll;     /**< R#8 as this line started */
  uint8_t vscroll;     /**< R#9 as the picture started */
  uint8_t lineCounter; /**< lines to the next line interrupt */
} pico9918_sms_t;

#endif
