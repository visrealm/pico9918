'
' Project: pico9918
'
' PICO9918 Configurator
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'

' Video submenu: Driver / VGA mode / SCART mode (these require a reboot),
' CRT scanlines and Scanline sprites.

' Tracked fields for the Video dirty flag. To add a field, append here and
' bump VIDEO_FIELD_COUNT.
CONST VIDEO_FIELD_COUNT = 5
videoFields:
    DATA BYTE PICO9918_CONF_DISP_DRIVER_PREF
    DATA BYTE PICO9918_CONF_VGA_MODE
    DATA BYTE PICO9918_CONF_SCART_MODE
    DATA BYTE PICO9918_CONF_CRT_SCANLINES
    DATA BYTE PICO9918_CONF_SCANLINE_SPRITES

recomputeVideoDirty: PROCEDURE
    g_videoDirty = FALSE
    FOR I = 0 TO VIDEO_FIELD_COUNT - 1
        videoFieldIdx = videoFields(I)
        IF tempConfigValues(videoFieldIdx) <> savedConfigValues(videoFieldIdx) THEN
            g_videoDirty = TRUE
        END IF
    NEXT I
    END

videoMenu: PROCEDURE

    DRAW_TITLE("VIDEO")

    GOSUB pushMenuCtx
    SET_MENU_CTX(MENU_OFFSET_VIDEO, MENU_COUNT_VIDEO, 1, MENU_TITLE_ROW + 3)
    g_currentMenuIndex = MENU_INDEX_OFFSET

    GOSUB renderMenu
    GOSUB initSprites

    GOSUB delay

    WHILE 1

        IF g_currentMenuIndex = MENU_INDEX_SPRITES THEN
            GOSUB animateSprites  ' do this first to ensure it's done within a frame
        ELSE
            WAIT
        END IF

        GOSUB menuLoop

        IF NAV(NAV_CANCEL) THEN EXIT WHILE

        IF valueChanged THEN
            RENDER_MENU_ROW(g_currentMenuIndex)
            WAIT
            vdpOptId = MENU_DATA(g_currentMenuIndex, CONF_INDEX)
            IF vdpOptId < 200 THEN
                VDP_CONFIG(vdpOptId) = currentValueIndex
            END IF

            ' TRAP: SELECT CASE on a byte compares a stale low byte in CVBasic's TI-99 output
            IF vdpOptId = PICO9918_CONF_CRT_SCANLINES THEN VDP_REG(50) = currentValueIndex * $04
            IF vdpOptId = PICO9918_CONF_SCANLINE_SPRITES THEN VDP_REG(30) = pow2(currentValueIndex + 2)

            IF vdpOptId = CONF_MENU_CANCEL THEN EXIT WHILE
            GOSUB delay
        END IF

    WEND

    GOSUB hideSprites
    GOSUB popMenuCtx
    SET_MENU(MENU_ID_MAIN)

    GOSUB recomputeVideoDirty

    END
