'
' Project: pico9918
'
' Banks from a file on the NABU network adapter, for CVBasic programs too big for memory
'
' Copyright (c) 2026 Troy Schrapel
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'
' Needs net-file.bas, and a bank file made by tools/netbanks.py, which also writes a .bas
' file to INCLUDE before this one. The program provides:
'
'   DIM bankData(16384)     where BANKSEL puts a bank: #BANK_BYTES, the size given to netbanks.py
'
'   GOSUB bankFileOpen      tries each name in turn, and sets bankFileStatus
'   BANKSEL(n)              g_currentBank = n, or 0 if it could not be read
'
' INCLUDE this outside the program flow

CONST BANK_RECORDS = #BANK_BYTES / 128

CONST BANK_FILE_OPEN    = 1
CONST BANK_FILE_MISSING = 2
CONST BANK_FILE_SILENT  = 3

DEF FN BANKSEL(BANK) = g_currentBank = BANK : GOSUB selectBank

' file layout: a 128 byte header, then banks of #BANK_BYTES
'   header  0-5 "CVBANK", 6 first bank, 7 number of banks, 8-11 id
'   bank    its last 3 bytes are its number, then a checksum of all before that
bankFileOpen: PROCEDURE
    bankFileStatus = BANK_FILE_MISSING
    #bankName = VARPTR bankFileNames(0)
    WHILE PEEK(#bankName)
        bankTry = USR NETOPEN(#bankName)
        IF bankTry = 2 THEN
            bankFileStatus = BANK_FILE_SILENT
            RETURN
        END IF
        IF bankTry = 0 THEN
            bankFileStatus = BANK_FILE_OPEN
            #bankSum = USR NETREAD(VARPTR bankData(0), 0, 128)
            IF #bankSum <> 128 THEN bankFileStatus = BANK_FILE_MISSING
            FOR bankTry = 0 TO 5
                IF bankData(bankTry) <> bankFileMagic(bankTry) THEN bankFileStatus = BANK_FILE_MISSING
            NEXT bankTry
            FOR bankTry = 0 TO 3
                IF bankData(bankTry + 8) <> bankFileId(bankTry) THEN bankFileStatus = BANK_FILE_MISSING
            NEXT bankTry
            bankFileFirst = bankData(6)
            IF bankFileStatus = BANK_FILE_OPEN THEN RETURN
        END IF
        #bankName = #bankName + PEEK(#bankName) + 1
    WEND
    END

selectBank: PROCEDURE
    IF bankFileStatus <> BANK_FILE_OPEN THEN
        g_currentBank = 0
        RETURN
    END IF
    IF g_currentBank < bankFileFirst THEN RETURN
    #bankRecord = g_currentBank - bankFileFirst
    #bankRecord = #bankRecord * BANK_RECORDS + 1
    FOR bankTry = 1 TO 3
        #bankSum = USR NETREAD(VARPTR bankData(0), #bankRecord, #BANK_BYTES)
        IF #bankSum = 0 THEN bankTry = 3
        IF #bankSum = #BANK_BYTES THEN
            #bankSum = USR BANKSUM(VARPTR bankData(0), #BANK_BYTES - 2)
            IF #bankSum = bankData(#BANK_BYTES - 2) + bankData(#BANK_BYTES - 1) * 256 THEN
                IF bankData(#BANK_BYTES - 3) = g_currentBank THEN RETURN
            END IF
        END IF
    NEXT bankTry
    g_currentBank = 0
    END

bankFileMagic:
    DATA BYTE "CVBANK"

    ' sum = rotate left(sum) + byte, over the DE bytes at HL
    ASM BANKSUM:
    ASM     ld b,d
    ASM     ld c,e
    ASM     ld de,0
    ASM .byte:
    ASM     ex de,hl
    ASM     add hl,hl
    ASM     jr nc,.rotated
    ASM     inc l
    ASM .rotated:
    ASM     ld a,(de)
    ASM     inc de
    ASM     add a,l
    ASM     ld l,a
    ASM     jr nc,.added
    ASM     inc h
    ASM .added:
    ASM     ex de,hl
    ASM     dec bc
    ASM     ld a,b
    ASM     or c
    ASM     jr nz,.byte
    ASM     ex de,hl
    ASM     ret
