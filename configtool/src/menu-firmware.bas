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

CONST PICO_MODEL_RP2040 = 1
CONST PICO_MODEL_RP2350 = 2

#if HAS_FIRMWARE
' convert .UF2 block number to name table location for visualization
' two firmware blocks share one cell to keep the popup within screen limits
DEF FN BLOCKPOS(#I) = XY(((#I) / 2) % 30 + 1, ((#I) / 2) / 30 + a_popupTop + 2)

#endif

CONST FWROWS = ((#FIRMWARE_BLOCKS + 1) / 2 - 1) / 30 + 2

' -----------------------------------------------------------------------------
' open the firmware menu
' -----------------------------------------------------------------------------
firmwareMenu: PROCEDURE

    GOSUB pushMenuCtx
    ' g_menuTopRow inherited from caller (= MENU_TITLE_ROW + 3 from
    ' renderMainMenu); used here only as the anchor for status text.

    DRAW_TITLE("FIRMWARE UPDATE")

    PRINT AT XY(4, g_menuTopRow - 1), "Current version : v",verMajor, ".", verMinor, ".", verPatch
    preValue = verPre: GOSUB printPrerelease
    PRINT AT XY(4, g_menuTopRow), "New version     : v",FIRMWARE_MAJOR_VER,".",FIRMWARE_MINOR_VER,".",FIRMWARE_PATCH_VER
    preValue = FIRMWARE_PRERELEASE: GOSUB printPrerelease


#if BANKED_COMBINED

    ' Determine which firmware section to use based on detected hardware
    VDP_STATUS_REG = 12
    VDP_REG(58) = PICO9918_CONF_PICO_MODEL
    fwModel = VDP_STATUS
    VDP_STATUS_REG0
    IF fwModel = PICO_MODEL_RP2350 THEN
        #fwBlocks = #FIRMWARE_BLOCKS_2350
        fwStartBank = FIRMWARE_2350_START_BANK
        fwBanks = FIRMWARE_BANKS_2350
    ELSE
        #fwBlocks = #FIRMWARE_BLOCKS_2040
        fwStartBank = 2
        fwBanks = FIRMWARE_BANKS_2040
    END IF

#elif HAS_FIRMWARE

    #fwBlocks = #FIRMWARE_BLOCKS
    fwStartBank = 2
    fwBanks = FIRMWARE_BANKS

#endif

#if HAS_FIRMWARE

    GOSUB verifyCartridgeFirmware

    IF STATUS THEN

        R = g_menuTopRow + 11: GOSUB emptyRowR

        DRAW_POPUP_WY("Update firmware?", 5, 20, 1)

        GOSUB confirmationMenuLoop

        R = 19: GOSUB emptyRowR

        IF confirm THEN

            DRAW_POPUP_WY("Upgrading firmware :        ", FWROWS, 30, 1)

            WAIT

            FOR #FWBLOCK = 0 TO #fwBlocks - 1
                PRINT AT BLOCKPOS(#FWBLOCK), CHR$(1)
            NEXT #FWBLOCK

            GOSUB firmwareWriteAndVerify
        END IF
    ELSE
        GOSUB waitForInput
    END IF
#endif

    GOSUB popMenuCtx
    SET_MENU(MENU_ID_MAIN)
    END

#if HAS_FIRMWARE

' -----------------------------------------------------------------------------
' verify the firmware on this cart can be read in full
' -----------------------------------------------------------------------------
verifyCartridgeFirmware: PROCEDURE

    #FWBLOCK = 0
    STATUS = 1

    VDP_DISABLE_INT
#endif
#if NABU
    PRINT AT XY(2, g_menuTopRow + 11), "Looking for new firmware..."
    GOSUB bankFileOpen
    IF bankFileStatus <> BANK_FILE_OPEN THEN
        IF bankFileStatus = BANK_FILE_SILENT THEN
            PRINT AT XY(2, g_menuTopRow + 5), "No answer from the network"
            PRINT AT XY(2, g_menuTopRow + 6), "adapter"
        ELSE
            PRINT AT XY(2, g_menuTopRow + 5), "The firmware file for this"
            PRINT AT XY(2, g_menuTopRow + 6), "version was not found"
        END IF
        PRINT AT XY(1, g_menuTopRow + 11), "   No new firmware to install  "
        STATUS = 0
        VDP_ENABLE_INT
        RETURN
    END IF
#endif
#if HAS_FIRMWARE

    PRINT AT XY(2, g_menuTopRow + 11), "Verifying new firmware data..."

    I = 0
    FOR B = fwStartBank TO fwStartBank + fwBanks - 1
        BANKSEL(B)
        #FWOFFSET = 0
        PRINT AT XY(8, g_menuTopRow + 5), "Checking Bank: ", B

        IF BANK_LOADED <> B THEN
            STATUS = 0
            PRINT AT XY(2, g_menuTopRow + 5), "Bank marker mismatch: ", BANK_LOADED, " <> ", B
        ELSE
            FOR BL = 1 TO FIRMWARE_BLOCKS_PER_BANK

                blockFailed = FALSE

                FOR #UF2OFFSET = 0 TO 8
                    IF bankData(#FWOFFSET + #UF2OFFSET) <> uf2Header(#UF2OFFSET) THEN
                        blockFailed = TRUE
                        PRINT AT XY(2, g_menuTopRow + 7), "Block start marker not found"
                        EXIT FOR
                    END IF
                NEXT #UF2OFFSET

                #UF2BLOCK = bankData(#FWOFFSET + 20) + (bankData(#FWOFFSET + 21) * 256)

                IF #UF2BLOCK <> #FWBLOCK THEN
                    PRINT AT XY(1, g_menuTopRow + 7), "Block seq. mismatch: ", #UF2BLOCK, " <> ", #FWBLOCK
                    blockFailed = TRUE
                END IF

                FOR #UF2OFFSET = #FIRMWARE_BLOCK_BYTES - 4 TO #FIRMWARE_BLOCK_BYTES - 1
                    IF bankData(#FWOFFSET + #UF2OFFSET) <> uf2Header(#UF2OFFSET - 256) THEN
                        blockFailed = TRUE
                        PRINT AT XY(2, g_menuTopRow + 7), "Block end marker not found"
                        EXIT FOR
                    END IF
                NEXT #UF2OFFSET

                IF blockFailed THEN
                    PRINT AT XY(2, g_menuTopRow + 5), "Bank: ", B, ", Block: ", #FWBLOCK, " FAILED!"
                    STATUS = 0
                END IF

                IF STATUS = 0 THEN EXIT FOR

                #FWOFFSET = #FWOFFSET + #FIRMWARE_BLOCK_BYTES
                #FWBLOCK = #FWBLOCK + 1
                IF #FWBLOCK = #fwBlocks THEN EXIT FOR
            NEXT BL

        END IF
        IF STATUS = 0 THEN EXIT FOR
    NEXT B

    BANKSEL(1)

    IF STATUS = 1 THEN
        PRINT AT XY(1, g_menuTopRow + 11), "  New firmware data is valid   "
    ELSE
        PRINT AT XY(1, g_menuTopRow + 11), " New firmware data is invalid  "
    END IF

    VDP_ENABLE_INT

    END

' -----------------------------------------------------------------------------
' write the firmware
' -----------------------------------------------------------------------------
firmwareWriteAndVerify: PROCEDURE

    #FWBLOCK = 0

    STATUS = 1

    FOR B = fwStartBank TO fwStartBank + fwBanks - 1
        BANKSEL(B)
#endif
#if NABU

        ' TRAP: the old firmware is erased by now. Giving up here would need a USB update
        WHILE BANK_LOADED <> B
            PRINT AT XY(0, MENU_HELP_ROW), "Network error, any key to retry "
            GOSUB waitForInput
            PRINT AT XY(0, MENU_HELP_ROW), "                                "
            GOSUB bankFileOpen
            BANKSEL(B)
        WEND
#endif
#if HAS_FIRMWARE
        #FWOFFSET = 0
        FOR BL = 1 TO FIRMWARE_BLOCKS_PER_BANK
            VDP_DISABLE_INT

            DEFINE VRAM #VDP_FIRMWARE_DATA, #FIRMWARE_BLOCK_BYTES, VARPTR bankData(#FWOFFSET)
            PRINT AT XY(23, a_popupTop), <3>(#FWBLOCK + 1),"/",#fwBlocks

            FWST = $c0 OR (#VDP_FIRMWARE_DATA / 256)

            VDP_REG($3F) = FWST
            R = 0
            WHILE (FWST AND $80)
                VDP_STATUS_REG = 2
                FWST = VDP_STATUS
                VDP_STATUS_REG0
                R = R + 1
            WEND

            IF FWST AND $1c THEN
                PRINT AT BLOCKPOS(#FWBLOCK), CHR$(2)
                STATUS = 0
                cellOk = FALSE
            ELSE
                ' two firmware blocks share one cell; only mark the cell done
                ' once both halves wrote cleanly, so an error is never overwritten
                IF (#FWBLOCK AND 1) = 0 THEN
                    cellOk = TRUE
                END IF
                IF cellOk AND (((#FWBLOCK AND 1) = 1) OR (#FWBLOCK + 1 = #fwBlocks)) THEN
                    PRINT AT BLOCKPOS(#FWBLOCK), CHR$(0)
                END IF
            END IF


            VDP_ENABLE_INT

            I = I + 1

            WAIT

            #FWOFFSET = #FWOFFSET + #FIRMWARE_BLOCK_BYTES
            #FWBLOCK = #FWBLOCK + 1
            IF #FWBLOCK = #fwBlocks THEN EXIT FOR
        NEXT BL
    NEXT B

    BANKSEL(1)

    IF STATUS = 0 THEN
        GOSUB failedMessage
        GOSUB waitForInput
        RETURN
    END IF

    PRINT AT XY(0, MENU_HELP_ROW), " Firmware written. Press any key"
    GOSUB waitForInput
    GOSUB clearScreen

    g_restart = g_canRestart
    IF g_restart THEN RETURN

    DRAW_TITLE("UPDATE COMPLETE")
    PRINT AT XY(2, MENU_TITLE_ROW + 4), "Turn the computer off and on"
    PRINT AT XY(2, MENU_TITLE_ROW + 5), "to start the new firmware."
    PRINT AT XY(0, MENU_HELP_ROW), "                                "

    WHILE 1
        WAIT
    WEND
    END

uf2Header:
  DATA BYTE $55, $46, $32, $0a ' magic start 0
  DATA BYTE $57, $51, $5d, $9e ' magic start 1

  DATA BYTE $00, $20, $00, $00 ' flags
  DATA BYTE $00, $00, $00, $10 ' target address
  DATA BYTE $00, $01, $00, $00 ' payload size (256)
  DATA BYTE $00, $00, $00, $00 ' block No
  DATA BYTE $ef, $00, $00, $00 ' block count
  DATA BYTE $56, $ff, $8b, $e4 ' family Id

  DATA BYTE $30, $6f, $b1, $0a ' magic end

#endif
