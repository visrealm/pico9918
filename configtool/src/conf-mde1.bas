'
' Project: pico9918
'
' PICO9918 Configurator
'
' Copyright (c) 2026 Troy Schrapel
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'

CONST MDE1_PROBE_COUNT    = 32
CONST MDE1_PROBE_PASS     = $40
CONST MDE1_PROBE_INVERTED = $80

' -----------------------------------------------------------------------------
' probe MDE1 with writes that each name their own port. sets mde1Ok, mde1Result
' -----------------------------------------------------------------------------
mde1Probe: PROCEDURE
    VDP_DISABLE_INT
    VDP_CONFIG(PICO9918_CONF_MDE1_PROBE) = MDE1_PROBE_COUNT

    mde1Port = 2
    FOR I = 1 TO MDE1_PROBE_COUNT
        mde1Port = mde1Port * 5 + 3
        #mde1Arg = mde1Port / 64
        #mde1Arg = #mde1Arg * 257
        #mde1Arg = USR WRTVDPP(#mde1Arg)
    NEXT I

    VDP_STATUS_REG = 12
    VDP_REG(58) = PICO9918_CONF_MDE1_PROBE
    mde1Result = VDP_STATUS
    mde1Ok = (mde1Result = MDE1_PROBE_PASS)
    VDP_STATUS_REG0
    VDP_CONFIG(PICO9918_CONF_MDE1_PROBE) = 0
    VDP_ENABLE_INT
    END

' -----------------------------------------------------------------------------
' probe MDE1 and record the answer as the MDE1 mode
' -----------------------------------------------------------------------------
mde1Refresh: PROCEDURE
    GOSUB mde1Probe
    tempConfigValues(PICO9918_CONF_MDE1_MODE) = mde1Ok AND 1
    VDP_CONFIG(PICO9918_CONF_MDE1_MODE) = tempConfigValues(PICO9918_CONF_MDE1_MODE)
    END

' -----------------------------------------------------------------------------
' a menu row changed: when it picked the V9938 or V9958, say whether it is full or limited
' -----------------------------------------------------------------------------
mde1Gate: PROCEDURE
    IF vdpOptId = PICO9918_CONF_VDP_BASE THEN
        IF tempConfigValues(vdpOptId) = 1 OR tempConfigValues(vdpOptId) = 2 THEN
            GOSUB mde1Refresh
            IF mde1Ok THEN
                PRINT AT XY(0, MENU_HELP_ROW), "  V99x8: full (MDE1 detected)   "
            ELSEIF mde1Result = MDE1_PROBE_INVERTED THEN
                PRINT AT XY(0, MENU_HELP_ROW), " V99x8 limited (MDE1 inverted)  "
            ELSE
                PRINT AT XY(0, MENU_HELP_ROW), " V99x8 limited (MDE1 not found) "
            END IF
        END IF
    END IF
    END
