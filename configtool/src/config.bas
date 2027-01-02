'
' Project: pico9918
'
' PICO9918 Configurator
'
' Copyright (c) 2024 Troy Schrapel
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'

' -----------------------------------------------------------------------------
' reset options to defaults
' -----------------------------------------------------------------------------
resetOptions: PROCEDURE
    VDP_DISABLE_INT
    g_resetPending = TRUE   ' next save bypasses the display-change confirm flow
    FOR I = 0 TO CONF_COUNT - 1
        tempConfigValues(I) = 0
    NEXT I
    
    g_paletteDirty = FALSE
    FOR I = 0 TO 31
        tempConfigValues(128 + I) = defPal(I)
        IF tempConfigValues(128 + I) <> savedConfigValues(128 + I) THEN g_paletteDirty = TRUE
    NEXT I

    g_diagDirty = FALSE
    FOR I = PICO9918_CONF_DIAG TO PICO9918_CONF_DIAG_ADDRESS
        IF tempConfigValues(I) <> savedConfigValues(I) THEN g_diagDirty = TRUE
    NEXT I
    IF tempConfigValues(PICO9918_CONF_DIAG_CONFIG) <> savedConfigValues(PICO9918_CONF_DIAG_CONFIG) THEN g_diagDirty = TRUE

    GOSUB recomputeVideoDirty

    FOR I = 0 TO CONF_COUNT - 1
        VDP_CONFIG(I) = tempConfigValues(I)
    NEXT I

    GOSUB applyConfigValues
    GOSUB renderMainMenu
    VDP_ENABLE_INT
    END

' Settings that only take effect after a reboot. To add a field, append here
' and bump REBOOT_FIELD_COUNT.
CONST REBOOT_FIELD_COUNT = 5
rebootFields:
    DATA BYTE PICO9918_CONF_VDP_BASE
    DATA BYTE PICO9918_CONF_CLOCK_PRESET_ID
    DATA BYTE PICO9918_CONF_DISP_DRIVER_PREF
    DATA BYTE PICO9918_CONF_VGA_MODE
    DATA BYTE PICO9918_CONF_SCART_MODE

' -----------------------------------------------------------------------------
' save the current config to PICO9918 flash
' -----------------------------------------------------------------------------
saveOptions: PROCEDURE

#if V9938_PROBE
    I = tempConfigValues(PICO9918_CONF_VDP_BASE)
    IF I = 1 OR I = 2 THEN GOSUB mde1Refresh
#endif

    tempConfigValues(PICO9918_CONF_HOST_MACHINE) = HOST_MACHINE
    VDP_CONFIG(PICO9918_CONF_HOST_MACHINE) = HOST_MACHINE

    ' factory reset takes the FORCED path so the user isn't asked to confirm
    ' a change they just chose
    IF g_resetPending THEN
        VDP_CONFIG(PICO9918_CONF_SAVE_FORCED) = 1
        g_resetPending = FALSE
    ELSE
        VDP_CONFIG(PICO9918_CONF_SAVE_TO_FLASH) = 1
    END IF

    rebootNeeded = FALSE
    FOR I = 0 TO REBOOT_FIELD_COUNT - 1
        rebootFieldIdx = rebootFields(I)
        IF savedConfigValues(rebootFieldIdx) <> tempConfigValues(rebootFieldIdx) THEN rebootNeeded = TRUE
    NEXT I
    IF rebootNeeded THEN g_restart = g_canRestart

    ' update device values again
    FOR I = 0 TO CONF_COUNT - 1
        savedConfigValues(I) = tempConfigValues(I)
    NEXT I

    g_paletteDirty = FALSE
    g_diagDirty = FALSE
    g_videoDirty = FALSE

    GOSUB renderMainMenu

    END

' -----------------------------------------------------------------------------
' load config values from VDP to tempConfigValues() and savedConfigValues() arrays
' -----------------------------------------------------------------------------
vdpLoadConfigValues: PROCEDURE
#if F18A_TESTING
    FOR I = 0 TO CONF_COUNT - 1
        tempConfigValues(I) = 0
        savedConfigValues(I) = 0
    NEXT I
    FOR I = 0 TO 31
        tempConfigValues(128 + I) = defPal(I)
        savedConfigValues(128 + I) = defPal(I)
    NEXT I
    g_mainSkip = 1
#else
    VDP_STATUS_REG = 12    ' read config register
    FOR I = 0 TO CONF_COUNT - 1
        VDP_REG(58) = I
        optValue = VDP_STATUS            
        tempConfigValues(I) = optValue
        savedConfigValues(I) = optValue
    NEXT I

    ' TRAP: v1.x never writes this byte, so it can read back what a later version saved
    VDP_REG(58) = PICO9918_CONF_CAPS
    optValue = VDP_STATUS
    g_mainSkip = 1
    g_canRestart = FALSE
    g_vdpBases = 1
    IF verMajor >= 2 AND optValue <> $FF THEN
        g_mainSkip = 1 - (optValue AND 1)
        g_vdpBases = (optValue AND 7) * 2 + 1
        IF optValue AND $80 THEN g_canRestart = TRUE
    END IF
    VDP_STATUS_REG0
#endif
    END

' -----------------------------------------------------------------------------
' restart the PICO9918, and leave it alone until it is back
' -----------------------------------------------------------------------------
restartDevice: PROCEDURE
    PRINT AT XY(5, 11), "Restarting PICO9918..."
    PRINT AT XY(2, 13), "Screen will go blank briefly"
    VDP_ENABLE_INT
    FOR I = 1 TO 180
        WAIT
    NEXT I
    VDP_DISABLE_INT
    VDP_CONFIG(PICO9918_CONF_REBOOT) = 1
    FOR #I = 0 TO 20000
    NEXT #I
    END

' -----------------------------------------------------------------------------
' apply current options to the PICO9918
' -----------------------------------------------------------------------------
applyConfigValues: PROCEDURE
    VDP_REG(50) = tempConfigValues(PICO9918_CONF_CRT_SCANLINES) * 4         ' set crt scanlines
    VDP_REG(30) = pow2(tempConfigValues(PICO9918_CONF_SCANLINE_SPRITES) + 2)   ' set scanline sprites

    ' write the user's configured palette to page 0 (the target VDP palette)
    PAL_PORT(PAL_PAGE_TARGET, 0)
    DEFINE VRAM 0, 32, VARPTR tempConfigValues(128)
    PAL_PORT_END

    END
