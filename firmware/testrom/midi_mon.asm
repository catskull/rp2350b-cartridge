; mGB cart MIDI monitor ROM: 32 KB, no mapper, DMG mode.
;
; Polls the cart MIDI register (SPEC 7.1: $7FF0 pops the next byte, $FD = empty) and prints every byte in hex.
; A status byte (bit 7 set) starts a new line, so each line is one MIDI message. 14 lines, wrapping to the top.
; Header: interface version ($7FF2, 01 expected; FF means the cart is not serving the registers) and a byte count.
;
; Build: ./build.sh

DEF rSTAT EQU $FF41
DEF rSCY  EQU $FF42
DEF rSCX  EQU $FF43
DEF rLY   EQU $FF44
DEF rBGP  EQU $FF47
DEF rLCDC EQU $FF40
DEF rNR52 EQU $FF26
DEF rIE   EQU $FFFF

DEF MIDI_POP EQU $7FF0
DEF MIDI_VER EQU $7FF2
DEF MIDI_EMPTY EQU $FD

DEF MAP EQU $9800
DEF LOG_TOP EQU MAP + 4 * 32               ; first log row
DEF LOG_END EQU MAP + 18 * 32              ; one past the last log row
DEF PER_ROW EQU 6                          ; bytes per row: "XX XX XX XX XX XX"

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0

SECTION "Vars", HRAM
hCount: ds 2
hRow:   ds 2                               ; start of the current log row
hCur:   ds 2                               ; where the next byte goes
hCol:   ds 1                               ; bytes on the current row

SECTION "Main", ROM0[$0150]

INCLUDE "font.inc"

Start:
    di
    ld sp, $FFFE
    xor a
    ldh [rIE], a
    ldh [rNR52], a
.vbl:
    ldh a, [rLY]
    cp 144
    jr c, .vbl
    xor a
    ldh [rLCDC], a

    ld hl, $8000
    ld de, Font
    ld bc, FontEnd - Font
.font:
    ld a, [de]
    inc de
    ld [hli], a
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .font

    ld hl, MAP
    ld bc, 32 * 32
.clr:
    xor a
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .clr

    ld hl, MAP + 0 * 32 + 1
    ld de, sTitle
    call PutStr
    ld hl, MAP + 2 * 32 + 1
    ld de, sIf
    call PutStr
    ld hl, MAP + 2 * 32 + 9
    ld de, sCount
    call PutStr

    xor a
    ldh [hCount], a
    ldh [hCount + 1], a
    ldh [hCol], a
    ld a, LOW(LOG_TOP)
    ldh [hRow], a
    ld a, HIGH(LOG_TOP)
    ldh [hRow + 1], a
    ld a, LOW(LOG_TOP + 1)
    ldh [hCur], a
    ld a, HIGH(LOG_TOP + 1)
    ldh [hCur + 1], a

    xor a
    ldh [rSCX], a
    ldh [rSCY], a
    ld a, %11100100
    ldh [rBGP], a
    ld a, %10010001
    ldh [rLCDC], a

    ld a, [MIDI_VER]
    ld hl, MAP + 2 * 32 + 4
    call Hex8
    call ShowCount

Poll:
    ld a, [MIDI_POP]
    cp MIDI_EMPTY
    jr z, Poll
    call ShowByte
    jr Poll

; print byte a on the log
ShowByte:
    ld b, a
    bit 7, a
    jr z, .data
    ldh a, [hCol]                          ; status byte: new line unless this one is empty
    and a
    call nz, NewRow
    jr .put
.data:
    ldh a, [hCol]
    cp PER_ROW
    call z, NewRow
.put:
    ldh a, [hCur]
    ld l, a
    ldh a, [hCur + 1]
    ld h, a
    ld a, b
    call Hex8
    inc hl                                 ; leave a space
    ld a, l
    ldh [hCur], a
    ld a, h
    ldh [hCur + 1], a
    ld hl, hCol
    inc [hl]
    ld hl, hCount
    inc [hl]
    jr nz, ShowCount
    inc hl
    inc [hl]
ShowCount:
    ldh a, [hCount]
    ld c, a
    ldh a, [hCount + 1]
    ld b, a
    ld hl, MAP + 2 * 32 + 15
    ld a, b
    call Hex8
    ld a, c
    jp Hex8

; move to the next log row (wrapping) and blank it
NewRow:
    ldh a, [hRow]
    ld l, a
    ldh a, [hRow + 1]
    ld h, a
    ld de, 32
    add hl, de
    ld a, h
    cp HIGH(LOG_END)
    jr nz, .ok
    ld a, l
    cp LOW(LOG_END)
    jr nz, .ok
    ld hl, LOG_TOP
.ok:
    ld a, l
    ldh [hRow], a
    ld a, h
    ldh [hRow + 1], a
    push hl
    ld c, 20
.blank:
    ldh a, [rSTAT]
    and %10
    jr nz, .blank
    xor a
    ld [hli], a
    dec c
    jr nz, .blank
    pop hl
    inc hl
    ld a, l
    ldh [hCur], a
    ld a, h
    ldh [hCur + 1], a
    xor a
    ldh [hCol], a
    ret

; copy $FF-terminated string de to hl (LCD off only)
PutStr:
    ld a, [de]
    cp $FF
    ret z
    ld [hli], a
    inc de
    jr PutStr

; write a as 2 hex digits at hl (hl advances), waiting for VRAM access; clobbers d
Hex8:
    push af
    swap a
    call Nib
    pop af
Nib:
    and $0F
    inc a
    ld d, a
.w:
    ldh a, [rSTAT]
    and %10
    jr nz, .w
    ld [hl], d
    inc hl
    ret

sTitle: db "MIDI MONITOR", $FF
sIf:    db "IF", $FF
sCount: db "COUNT", $FF
