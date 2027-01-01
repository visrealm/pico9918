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

' menu helpers
DEF FN RENDER_MENU_ROW(R) = a_menuIndexToRender = R : WAIT : GOSUB renderMenuRow

' Menu "context" globals: MENU_INDEX_OFFSET, MENU_INDEX_COUNT, MENU_START_X,
' g_menuTopRow are all read by renderMenu / renderMenuRow / menuLoop. Every
' submenu must set them on entry and restore them on exit, otherwise its
' values leak into whatever menu runs next. SET_MENU_CTX sets all four;
' pushMenuCtx / popMenuCtx provide a single-deep save/restore.
DEF FN SET_MENU_CTX(OFFSET, COUNT, START_X, TOP_ROW) = MENU_INDEX_OFFSET = OFFSET : MENU_INDEX_COUNT = COUNT : MENU_START_X = START_X : g_menuTopRow = TOP_ROW

' -----------------------------------------------------------------------------
' render all menu rows
' -----------------------------------------------------------------------------
renderMainMenu: PROCEDURE
    SET_MENU_CTX(MENU_OFFSET_MAIN + g_mainSkip, MENU_COUNT_MAIN - g_mainSkip, 1, MENU_TITLE_ROW + 3)
    GOSUB renderMenu
    R = g_menuTopRow + MENU_INDEX_COUNT : GOSUB emptyRowR
    END

renderMenu: PROCEDURE
    FOR a_menuIndexToRender = MENU_INDEX_OFFSET TO MENU_INDEX_OFFSET + MENU_INDEX_COUNT - 1
        GOSUB renderMenuRow
    NEXT a_menuIndexToRender
    END

' -----------------------------------------------------------------------------
' single-deep save/restore for the menu context globals. submenus that need
' to nest (currently: paletteMenu and confirmationMenuLoop) must not call
' push twice without an intervening pop.
' -----------------------------------------------------------------------------
pushMenuCtx: PROCEDURE
    g_savedMenuOffset  = MENU_INDEX_OFFSET
    g_savedMenuCount   = MENU_INDEX_COUNT
    g_savedMenuStartX  = MENU_START_X
    g_savedMenuTopRow  = g_menuTopRow
    g_savedMenuIndex   = g_currentMenuIndex
    END

popMenuCtx: PROCEDURE
    MENU_INDEX_OFFSET   = g_savedMenuOffset
    MENU_INDEX_COUNT    = g_savedMenuCount
    MENU_START_X        = g_savedMenuStartX
    g_menuTopRow        = g_savedMenuTopRow
    g_currentMenuIndex  = g_savedMenuIndex
    END

' -----------------------------------------------------------------------------
' render a menu row. Arguments: a_menuIndexToRender
' -----------------------------------------------------------------------------
renderMenuRow: PROCEDURE
    ' don't render special index 255
    MENU_INDEX_POSITION = a_menuIndexToRender - MENU_INDEX_OFFSET

    optId = MENU_DATA(a_menuIndexToRender, CONF_INDEX)
    confIndex = optId
    IF optId = 255 THEN R = g_menuTopRow + MENU_INDEX_POSITION : GOSUB emptyRowR : RETURN
    
    ' pre-compute row offset. we'll need this a few times
    #ROWOFFSET = XY(0, g_menuTopRow + MENU_INDEX_POSITION)

    ' (position + 1) % 10 keeps the 10th item printable as "0." in 2 chars
    PRINT AT #ROWOFFSET + MENU_START_X, " ", (MENU_INDEX_POSITION + 1) % 10, ". "

    ' output menu label
    #addr = #VDP_NAME_TAB + #ROWOFFSET + MENU_START_X
    DEFINE VRAM #addr + 4, CONF_LABEL_LEN, VARPTR configMenuData(a_menuIndexToRender * CONF_STRUCT_LEN + CONF_LABEL)
    IF MENU_START_X < 2 THEN PRINT AT #ROWOFFSET + MENU_START_X + 20, "            "

    ' determine and output config option value label
    valuesCount = MENU_DATA(a_menuIndexToRender, CONF_NUM_VALUES)
    IF valuesCount > 0 THEN
        valuesBaseIndex = MENU_DATA(a_menuIndexToRender, CONF_VALUES_IND)
        IF confIndex < CONF_COUNT THEN
            currentValueOffset = tempConfigValues(confIndex)
        ELSEIF confIndex = CONF_MENU_RESET THEN
            currentValueOffset = g_palettePreset
        ELSE
            currentValueOffset = 0
        END IF

        ' output option value
        DEFINE VRAM #addr + 22, 6, VARPTR configMenuOptionValueData((valuesBaseIndex + currentValueOffset) * CONF_VALUE_LABEL_LEN)
    END IF

    configDirty = configMenuData(a_menuIndexToRender * CONF_STRUCT_LEN + CONF_NUM_VALUES) > 0
    IF confIndex < CONF_COUNT THEN
        configDirty = configDirty AND (savedConfigValues(confIndex) <> tempConfigValues(confIndex))
    END IF
    configDirty = configDirty OR ((optId = CONF_MENU_PALETTE) AND g_paletteDirty)
    configDirty = configDirty OR ((optId = CONF_MENU_DIAG) AND g_diagDirty)
    configDirty = configDirty OR ((optId = CONF_MENU_VIDEO) AND g_videoDirty)
    
    ' if the config option is "dirty" output an asterix next to it
    IF configDirty THEN
        PRINT AT #ROWOFFSET + 30 - MENU_START_X, "*"
    END IF    

    ' if this is the current menu item - highlight it
    IF a_menuIndexToRender = g_currentMenuIndex THEN
        GOSUB highlightMenuRow
    END IF
    END

' -----------------------------------------------------------------------------
' the current row's value count. The Base VDP row offers V9958 only where the firmware has it
' -----------------------------------------------------------------------------
valueCount: PROCEDURE
    tempConfigValuesCount = MENU_DATA(g_currentMenuIndex, CONF_NUM_VALUES)
    IF currentOptionIndex = PICO9918_CONF_VDP_BASE THEN tempConfigValuesCount = g_vdpBaseCount
    END

' -----------------------------------------------------------------------------
' highlight a menu row. Arguments: a_menuIndexToRender
' -----------------------------------------------------------------------------
highlightMenuRow: PROCEDURE
    ' Set MSB bit for all characters in this row which selects the
    ' "highlight" versions of the patterns
#if 1
    DIM rowBuffer(32)
    #addr = #VDP_NAME_TAB + #ROWOFFSET + MENU_START_X + 1
    length = 30 - (MENU_START_X * 2)
    DEFINE VRAM READ #addr, length, VARPTR rowBuffer(0)
    FOR I = 0 TO length
        rowBuffer(I) = rowBuffer(I) OR 128
    NEXT I
    DEFINE VRAM #addr, length, VARPTR rowBuffer(0)
#else
    FOR R = MENU_START_X + 1 TO 31 - MENU_START_X
        C = VPEEK(#VDP_NAME_TAB + #ROWOFFSET+ R)
        C = C OR 128
        VPOKE (#VDP_NAME_TAB + #ROWOFFSET + R), C
    NEXT R
#endif

   ' ends of highlight bar
    VPOKE (#VDP_NAME_TAB + #ROWOFFSET + MENU_START_X),  PATT_IDX_SELECTED_L
    VPOKE (#VDP_NAME_TAB + #ROWOFFSET + 31 - MENU_START_X), PATT_IDX_SELECTED_R

    ' output help line for the active menu item
    DEFINE VRAM #VDP_NAME_TAB + XY(0, MENU_HELP_ROW), 32, VARPTR configMenuData(a_menuIndexToRender * CONF_STRUCT_LEN + CONF_HELP)
    END

menuLoop: PROCEDURE

    lastMenuIndex = g_currentMenuIndex
    valueChanged = FALSE

    MIN_MENU_INDEX = MENU_INDEX_OFFSET
    MAX_MENU_INDEX = MENU_INDEX_OFFSET + MENU_INDEX_COUNT - 1

    currentOptionIndex = MENU_DATA(g_currentMenuIndex, CONF_INDEX)

    GOSUB updateNavInput

    ' <down> button pressed?
    IF NAV(NAV_DOWN) THEN  
        WHILE 1
            g_currentMenuIndex  = g_currentMenuIndex + 1
            IF g_currentMenuIndex > MAX_MENU_INDEX THEN g_currentMenuIndex = MIN_MENU_INDEX
            IF MENU_DATA(g_currentMenuIndex, CONF_INDEX) <> 255 THEN
                EXIT WHILE
            END IF
        WEND
    
    ' <up> button pressed?
    ELSEIF NAV(NAV_UP) THEN  
        WHILE 1
            IF g_currentMenuIndex = MIN_MENU_INDEX THEN
                g_currentMenuIndex = MAX_MENU_INDEX
            ELSE
                g_currentMenuIndex = g_currentMenuIndex - 1
            END IF
            IF MENU_DATA(g_currentMenuIndex, CONF_INDEX) <> 255 THEN
                EXIT WHILE
            END IF
        WEND

    ' '1'..'9' select positions 0..8; '0' selects position 9
    ELSEIF g_key > 0 AND g_key <= MENU_INDEX_COUNT THEN
        I = MENU_DATA(MIN_MENU_INDEX + g_key - 1, CONF_INDEX)
        IF I <> 255 THEN
            g_currentMenuIndex = MIN_MENU_INDEX + g_key - 1

            IF I > 200 THEN
                valueChanged = TRUE
            END IF
        END IF
    ELSEIF g_key = 0 AND MENU_INDEX_COUNT >= 10 THEN
        I = MENU_DATA(MIN_MENU_INDEX + 9, CONF_INDEX)
        IF I <> 255 THEN
            g_currentMenuIndex = MIN_MENU_INDEX + 9

            IF I > 200 THEN
                valueChanged = TRUE
            END IF
        END IF

    ' <fire>, <space> or <right> pressed? - next option value
    ELSEIF NAV(NAV_OK OR NAV_RIGHT) THEN
        GOSUB valueCount
        IF tempConfigValuesCount > 0 THEN
            IF currentOptionIndex < 200 THEN
                currentValueIndex = tempConfigValues(currentOptionIndex)
                currentValueIndex = currentValueIndex + 1
                IF currentValueIndex >= tempConfigValuesCount THEN currentValueIndex = 0
                tempConfigValues(currentOptionIndex) = currentValueIndex
            END IF
        END IF
        valueChanged = TRUE

    ' <left> pressed - previous option value
    ELSEIF NAV(NAV_LEFT) THEN
        GOSUB valueCount
        IF tempConfigValuesCount > 0 THEN
            IF currentOptionIndex < 200 THEN
                currentValueIndex = tempConfigValues(currentOptionIndex)
                currentValueIndex = currentValueIndex - 1
                IF currentValueIndex >= tempConfigValuesCount THEN currentValueIndex = tempConfigValuesCount - 1
                tempConfigValues(currentOptionIndex) = currentValueIndex
            END IF
        END IF
        valueChanged = TRUE
    END IF
    
    ' have we changed menu items?
    IF g_currentMenuIndex <> lastMenuIndex THEN
        RENDER_MENU_ROW(lastMenuIndex)
        RENDER_MENU_ROW(g_currentMenuIndex)

        IF g_currentMenuIndex <> MENU_INDEX_SPRITES THEN GOSUB hideSprites
        IF NOT valueChanged THEN GOSUB delay
    END IF
    END


' -----------------------------------------------------------------------------
' the top-level menu
' -----------------------------------------------------------------------------
mainMenu: PROCEDURE 
    
    DRAW_TITLE("MAIN MENU")

    g_currentMenuIndex = oldIndex

    GOSUB renderMainMenu

    GOSUB delay

    ' main menu loop
    WHILE 1

        WAIT

        GOSUB menuLoop

        ' has the value changed for this config option? (or we selected a submenu by number)
        IF valueChanged THEN
            RENDER_MENU_ROW(g_currentMenuIndex)
            WAIT
            vdpOptId = MENU_DATA(g_currentMenuIndex, CONF_INDEX)
#if V9938_PROBE
            GOSUB mde1Gate
#endif
            IF vdpOptId < 200 THEN
                VDP_CONFIG(vdpOptId) = currentValueIndex
            END IF

            menu = 0

            SELECT CASE vdpOptId
            	CASE CONF_MENU_FIRMWARE
                    menu = MENU_ID_FIRMWARE
            	CASE CONF_MENU_INFO
                    menu = MENU_ID_INFO
            	CASE CONF_MENU_DIAG
                    menu = MENU_ID_DIAG
            	CASE CONF_MENU_PALETTE
                    menu = MENU_ID_PALETTE
            	CASE CONF_MENU_VIDEO
                    menu = MENU_ID_VIDEO
            	CASE CONF_MENU_RESET
                    GOSUB resetOptions
            	CASE CONF_MENU_SAVE
                    GOSUB saveOptionsMenu
            END SELECT

            IF menu THEN
                SET_MENU(menu)
                EXIT WHILE
            END IF

            GOSUB delay
        END IF
        
    WEND

    oldIndex = g_currentMenuIndex

    END

confirmationMenuLoop: PROCEDURE

    GOSUB pushMenuCtx
    SET_MENU_CTX(MENU_OFFSET_POPUP, MENU_COUNT_POPUP, 6, a_popupTop + 3)
    g_currentMenuIndex = MENU_INDEX_OFFSET

    GOSUB renderMenu

    GOSUB delay

    confirm = FALSE

    ' main menu loop
    WHILE 1
        WAIT

        GOSUB menuLoop

        IF NAV(NAV_CANCEL) THEN EXIT WHILE

        IF valueChanged THEN
            vdpOptId = MENU_DATA(g_currentMenuIndex, CONF_INDEX)

            IF vdpOptId = CONF_MENU_OK THEN
                confirm = TRUE
            END IF

            EXIT WHILE
        END IF

    WEND

    GOSUB popMenuCtx
    END

successMessage: PROCEDURE
    ' if a setting that applies at boot has changed... inform reboot
    PRINT AT XY(0, MENU_HELP_ROW), " Success! "
    IF rebootNeeded THEN
        PRINT "** Reboot required ** "
    ELSE
        PRINT " Configuration saved  "
    END IF
    END


failedMessage: PROCEDURE
    PRINT AT XY(0, MENU_HELP_ROW), "Error! ** USB update required **"
    END

' -----------------------------------------------------------------------------
' save configuration
' -----------------------------------------------------------------------------
saveOptionsMenu: PROCEDURE

    configChanged = FALSE
    FOR I = 0 TO CONF_COUNT - 1
        IF savedConfigValues(I) <> tempConfigValues(I) THEN configChanged = TRUE
    NEXT I

    IF NOT (g_paletteDirty OR g_diagDirty OR configChanged) THEN
        PRINT AT XY(0, MENU_HELP_ROW), "  Skipped! No changes to save   "
        RETURN
    END IF

    oldIndex = g_currentMenuIndex

    ' prompt first

    ' remove highlight from main menu
    I = g_currentMenuIndex
    g_currentMenuIndex = 0
    RENDER_MENU_ROW(I)
    g_currentMenuIndex = I

    DRAW_POPUP_W("Save Changes?", 5, 20)

    GOSUB confirmationMenuLoop

    g_currentMenuIndex = oldIndex

    GOSUB renderMainMenu

    IF confirm THEN
        GOSUB saveOptions
        GOSUB successMessage
    END IF

    END


INCLUDE "conf-scanline-sprites.bas"
#if V9938_PROBE
INCLUDE "conf-mde1.bas"
#endif
