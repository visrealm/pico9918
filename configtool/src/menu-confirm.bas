'
' Project: pico9918
'
' PICO9918 Configurator
'
' Startup gates: checkFirmwareVersion (forced upgrade if device firmware is
' too old) and checkPendingDisplayChange (prompt user to confirm or revert
' an ARMED display change).
'

' Halt or force-update if device firmware is older than the embedded firmware,
' an earlier pre-release of the same version included.
checkFirmwareVersion: PROCEDURE
    ' (major << 12) | (minor << 8) | patch -- the introducedIn packing
    #deviceVer   = (verMajor * 4096) + (verMinor * 256) + verPatch
    #embeddedVer = (FIRMWARE_MAJOR_VER * 4096) + (FIRMWARE_MINOR_VER * 256) + FIRMWARE_PATCH_VER

    IF #deviceVer > #embeddedVer THEN RETURN

    ' same version: a final release (byte 7 = 0) outranks every pre-release
    IF #deviceVer = #embeddedVer THEN
        IF verPre = 0 THEN RETURN
        IF FIRMWARE_PRERELEASE THEN
            IF verPre >= FIRMWARE_PRERELEASE THEN RETURN
        END IF
    END IF

    GOSUB clearScreen
    DRAW_TITLE("FIRMWARE OUT OF DATE")

    PRINT AT XY(2, MENU_TITLE_ROW + 3), "Device firmware  : v", verMajor, ".", verMinor, ".", verPatch
    preValue = verPre: GOSUB printPrerelease
    PRINT AT XY(2, MENU_TITLE_ROW + 4), "Required version : v", FIRMWARE_MAJOR_VER, ".", FIRMWARE_MINOR_VER, ".", FIRMWARE_PATCH_VER
    preValue = FIRMWARE_PRERELEASE: GOSUB printPrerelease
    PRINT AT XY(2, MENU_TITLE_ROW + 6), "This configurator needs newer"
    PRINT AT XY(2, MENU_TITLE_ROW + 7), "firmware to work safely."

#if HAS_FIRMWARE
    PRINT AT XY(2, MENU_TITLE_ROW + 9), "Updating firmware now..."

    rebootNeeded = FALSE
    WHILE rebootNeeded = FALSE
        GOSUB clearScreen
        g_menuTopRow = MENU_TITLE_ROW + 3   ' firmwareMenu reads this for status text
        SET_MENU(MENU_ID_FIRMWARE)
        GOSUB firmwareMenu
    WEND

    GOSUB clearScreen
    DRAW_TITLE("REBOOT REQUIRED")
    PRINT AT XY(2, MENU_TITLE_ROW + 4), "Power cycle the host to load"
    PRINT AT XY(2, MENU_TITLE_ROW + 5), "the updated firmware."
#else
    PRINT AT XY(2, MENU_TITLE_ROW + 9), "Update via USB:"
    PRINT AT XY(2, MENU_TITLE_ROW + 10), "github.com/visrealm/pico9918"
    VDP_ENABLE_INT
#endif

    WHILE 1
        WAIT
    WEND
    END



checkPendingDisplayChange: PROCEDURE
    VDP_STATUS_REG = 12
    VDP_REG(58) = PICO9918_CONF_PENDING_STATE
    pendingState = VDP_STATUS
    VDP_STATUS_REG0

    IF pendingState <> PICO9918_PENDING_STATE_ARMED THEN RETURN

    DRAW_POPUP_W("Display change OK?", 6, 22)

    GOSUB confirmationMenuLoop

    IF confirm THEN
        VDP_CONFIG(PICO9918_CONF_PENDING_CONFIRM) = 1
    ELSE
        VDP_CONFIG(PICO9918_CONF_PENDING_CANCEL) = 1
        g_restart = g_canRestart
    END IF

    END
