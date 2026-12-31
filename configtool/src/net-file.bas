'
' Project: pico9918
'
' Files from the NABU network adapter for CVBasic programs
'
' Copyright (c) 2026 Troy Schrapel
'
' This code is licensed under the MIT license
'
' https://github.com/visrealm/pico9918
'
' The adapter opens files in its store folder, and http(s) addresses. INCLUDE this outside
' the program flow. Interrupts are off during a call: 16KB takes about 1.5 seconds, and an
' adapter which doesn't answer about 5, or 20 to open an address as that may be a download.
'
'   USR NETOPEN(#name)                      0 = open, 1 = no such file, 2 = no answer
'       #name is the address of the name's length, followed by the name
'   USR NETREAD(#buffer, #record, #bytes)   bytes read. A record is 128 bytes

    ASM NETOPEN:
    ASM     push hl
    ASM     call net_begin
    ASM     ld a,(net_handle)
    ASM     inc a
    ASM     jr z,.closed
    ASM     ld a,$a7        ; close
    ASM     call net_send
    ASM     ld a,(net_handle)
    ASM     call net_send
    ASM .closed:
    ASM     ld a,$ff
    ASM     ld (net_handle),a
    ASM     pop hl
    ASM     push hl
    ASM     ld de,5         ; a colon after http or https?
    ASM     add hl,de
    ASM     ld a,(hl)
    ASM     cp $3a
    ASM     jr z,.address
    ASM     inc hl
    ASM     ld a,(hl)
    ASM     cp $3a
    ASM     jr nz,.local
    ASM .address:
    ASM     ld a,20
    ASM     ld (net_patience),a
    ASM .local:
    ASM     pop hl
    ASM     push hl
    ASM     ld a,$a8        ; size, -1 = no such file. Opening one would create it
    ASM     call net_send_name
    ASM     call net_receive
    ASM     jr c,.silent
    ASM     ld e,a
    ASM     call net_receive
    ASM     jr c,.silent
    ASM     or e
    ASM     ld e,a
    ASM     call net_receive
    ASM     jr c,.silent
    ASM     or e
    ASM     ld e,a
    ASM     call net_receive
    ASM     jr c,.silent
    ASM     bit 7,a
    ASM     jr nz,.missing
    ASM     or e
    ASM     jr z,.missing
    ASM     pop hl
    ASM     push hl
    ASM     ld a,$a3        ; open, read only, any handle
    ASM     call net_send_name
    ASM     xor a
    ASM     call net_send
    ASM     xor a
    ASM     call net_send
    ASM     ld a,$ff
    ASM     call net_send
    ASM     call net_receive
    ASM     jr c,.silent
    ASM     ld (net_handle),a
    ASM     ld hl,0
    ASM     jr .end
    ASM .missing:
    ASM     ld hl,1
    ASM     jr .end
    ASM .silent:
    ASM     ld hl,2
    ASM .end:
    ASM     pop de
    ASM     jp net_end

    ASM NETREAD:
    ASM     push hl
    ASM     push bc
    ASM     push de
    ASM     call net_begin
    ASM     ld a,$a5        ; read: handle, 32 bit offset, 16 bit length
    ASM     call net_send
    ASM     ld a,(net_handle)
    ASM     call net_send
    ASM     pop de
    ASM     srl d
    ASM     rr e
    ASM     ld a,0
    ASM     rra
    ASM     call net_send
    ASM     ld a,e
    ASM     call net_send
    ASM     ld a,d
    ASM     call net_send
    ASM     xor a
    ASM     call net_send
    ASM     pop bc
    ASM     ld a,c
    ASM     call net_send
    ASM     ld a,b
    ASM     call net_send
    ASM     pop hl
    ASM     push hl
    ASM     call net_receive
    ASM     jr c,.end
    ASM     ld e,a
    ASM     call net_receive
    ASM     jr c,.end
    ASM     ld d,a          ; bytes that follow
    ASM     push hl
    ASM     ld h,b
    ASM     ld l,c
    ASM     or a
    ASM     sbc hl,de
    ASM     pop hl
    ASM     jr c,.end
    ASM .byte:
    ASM     ld a,d
    ASM     or e
    ASM     jr z,.end
    ASM     call net_receive
    ASM     jr c,.end
    ASM     ld (hl),a
    ASM     inc hl
    ASM     dec de
    ASM     jr .byte
    ASM .end:
    ASM     pop de
    ASM     or a
    ASM     sbc hl,de
    ASM     jp net_end

    ' drop what is left of an earlier answer: until 50 ms pass with nothing
    ASM net_begin:
    ASM     di
    ASM .drain:
    ASM     call net_listen
    ASM     ld de,3000
    ASM .wait:
    ASM     in a,($40)
    ASM     bit 1,a
    ASM     jr nz,.quiet
    ASM     in a,($80)
    ASM     jr .drain
    ASM .quiet:
    ASM     dec de
    ASM     ld a,d
    ASM     or e
    ASM     jr nz,.wait
    ASM     ret

    ' keys released during the call were missed, so all are up
    ASM net_end:
    ASM     ld a,5
    ASM     ld (net_patience),a
    ASM     xor a
    ASM     ld (nabu_data0),a
    ASM     ld (nabu_data1),a
    ASM     ld a,$0f
    ASM     ld (nabu_data2),a
    ASM     ld a,$0e
    ASM     out ($41),a
    ASM     ld a,$30
    ASM     out ($40),a
    ASM     ei
    ASM     ret

    ' the interrupt status in PSG port B tells when a byte can go, or has come
    ASM net_send:
    ASM     push af
    ASM     ld a,$0e
    ASM     out ($41),a
    ASM     ld a,$40
    ASM     out ($40),a
    ASM     ld a,$0f
    ASM     out ($41),a
    ASM .busy:
    ASM     in a,($40)
    ASM     bit 2,a
    ASM     jr nz,.busy
    ASM     pop af
    ASM     out ($80),a
    ASM net_listen:
    ASM     ld a,$0e
    ASM     out ($41),a
    ASM     ld a,$80
    ASM     out ($40),a
    ASM     ld a,$0f
    ASM     out ($41),a
    ASM     ret

    ASM net_send_name:
    ASM     call net_send
    ASM     ld b,(hl)
    ASM     ld a,b
    ASM     call net_send
    ASM .next:
    ASM     inc hl
    ASM     ld a,(hl)
    ASM     call net_send
    ASM     djnz .next
    ASM     ret

    ' a byte in A, or carry when none came for about net_patience seconds
    ASM net_receive:
    ASM     in a,($40)
    ASM     bit 1,a
    ASM     jr z,.ready
    ASM     push bc
    ASM     push de
    ASM     ld a,(net_patience)
    ASM     ld b,a
    ASM     ld de,0
    ASM .wait:
    ASM     in a,($40)
    ASM     bit 1,a
    ASM     jr z,.came
    ASM     dec de
    ASM     ld a,d
    ASM     or e
    ASM     jr nz,.wait
    ASM     djnz .wait
    ASM     pop de
    ASM     pop bc
    ASM     scf
    ASM     ret
    ASM .came:
    ASM     pop de
    ASM     pop bc
    ASM .ready:
    ASM     in a,($80)
    ASM     or a
    ASM     ret

    ASM net_handle: db $ff
    ASM net_patience: db 5
