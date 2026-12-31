'
' Project: pico9918
'
' PICO9918 Configurator (TI-99)
'
' Copyright (c) 2024 Troy Schrapel
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'

' The TI-99 implementation only has 8kB Banks
' Other implementations have 16kB banks.


#if NABU
    CONST BANK_SIZE = 0
    #INFO "No banking / No firmware upgrade"
#elif CREATIVISION
    CONST BANK_SIZE = 0
    #INFO "No banking / No firmware upgrade"
#elif SG1000
    CONST BANK_SIZE = 0
    #INFO "No banking / No firmware upgrade"
#elif TI994A
    CONST BANK_SIZE = 8
    CONST TI994A_BANKED = 1
    #INFO "TI-99/4A - 8KB BANK SIZE"
#elif NO_UPGRADE
    CONST BANK_SIZE = 0
    #INFO "No firmware upgrade"
#else
    CONST BANK_SIZE = 16
    CONST BANKED_16K = 1
    #INFO "Other - 16KB BANK SIZE"
#endif

#if NO_UPGRADE
    CONST HAS_FIRMWARE = 0
#elif NABU
    CONST HAS_FIRMWARE = 1
#else
    CONST HAS_FIRMWARE = BANK_SIZE
#endif

#if CREATIVISION
  CONST SPRITE_TEST = 0
  #INFO "CreatiVision - No sprite test"
#else
  CONST SPRITE_TEST = 1
#endif

#if TI994A
    INCLUDE "firmware_8k.h.bas"
#else
    INCLUDE "firmware_16k.h.bas"
#endif

#if HAS_FIRMWARE
    CONST BANKED_COMBINED = FIRMWARE_COMBINED
#else
    CONST BANKED_COMBINED = 0
#endif

#if F18A_TESTING
    #INFO "F18A testing mode"
#endif

GOTO main

' Bank layout:
'   bank 0 - dispatcher, menu engine, input, firmware writer, all shared code
'            (banksel.bas + core.bas plus everything they include except
'            menu-palette.bas and menu-info.bas)
'   bank 1 - menu-palette.bas and menu-info.bas
'   bank 2+ firmware payload (UF2 blocks consumed by firmwareWriteAndVerify)
'
' Only bank 0 may issue BANK SELECT, so any cross-bank call must go through
' a bank-0 trampoline (see banksel.bas), which also carries the BANK ROM size
' uf2cvb.py picked to fit this firmware.
#if NABU
DIM bankData(16384)
INCLUDE "firmware_16k.net.bas"
INCLUDE "net-file.bas"
INCLUDE "net-banks.bas"
DEF FN BANK_LOADED = g_currentBank
#else
INCLUDE "banksel.bas"
DEF FN BANK_LOADED = bank2Start(0)
#endif
INCLUDE "core.bas"

#if NO_UPGRADE
#elif TI994A
    INCLUDE "firmware_8k.bas"
#elif BANK_SIZE
    INCLUDE "firmware_16k.bas"
#endif
