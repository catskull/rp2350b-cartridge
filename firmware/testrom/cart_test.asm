; mGB cart test ROM: 32 KB, no mapper, DMG mode.
;
; Shows a status screen, then sums the whole ROM over the cart bus in a loop and compares the sum with the
; header's global checksum ($014E-$014F, which excludes those two bytes). Everything from $0800 up is
; pseudo-random fill, so a stuck, shorted or open address line (A0-A14) or data line (D0-D7) changes the sum.
; One pass takes about 0.4 s. The PASS counter climbing and FAIL staying at 0000 means the bus is clean.
;
; Build: ./build.sh  (rgbasm, rgblink -t, rgbfix)

DEF rSTAT EQU $FF41
DEF rSCY  EQU $FF42
DEF rSCX  EQU $FF43
DEF rLY   EQU $FF44
DEF rBGP  EQU $FF47
DEF rLCDC EQU $FF40
DEF rNR52 EQU $FF26
DEF rIE   EQU $FFFF

DEF MAP EQU $9800
MACRO AT    ; AT col, row -> BG map address
    REDEF _AT = MAP + (\2) * 32 + (\1)
ENDM

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0             ; logo, title and checksums filled in by rgbfix

SECTION "Vars", HRAM
hPass:  ds 2
hFail:  ds 2

SECTION "Main", ROM0[$0150]

INCLUDE "font.inc"

Start:
    di
    ld sp, $FFFE
    xor a
    ldh [rIE], a
    ldh [rNR52], a              ; sound off
.vbl:
    ldh a, [rLY]
    cp 144
    jr c, .vbl
    xor a
    ldh [rLCDC], a              ; LCD off: VRAM free to write

    ld hl, $8000                ; font: 1bpp -> 2bpp, colour 3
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

    ld hl, MAP                  ; clear the BG map
    ld bc, 32 * 32
.clr:
    xor a
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .clr

    AT 3, 2
    ld hl, _AT
    ld de, sTitle
    call PutStr
    AT 2, 6
    ld hl, _AT
    ld de, sWant
    call PutStr
    AT 2, 8
    ld hl, _AT
    ld de, sGot
    call PutStr
    AT 2, 11
    ld hl, _AT
    ld de, sPass
    call PutStr
    AT 2, 13
    ld hl, _AT
    ld de, sFail
    call PutStr

    xor a
    ldh [hPass], a
    ldh [hPass + 1], a
    ldh [hFail], a
    ldh [hFail + 1], a
    ldh [rSCX], a
    ldh [rSCY], a
    ld a, %11100100
    ldh [rBGP], a
    ld a, %10010001             ; LCD on, BG tiles at $8000, BG map $9800, BG on
    ldh [rLCDC], a

    ld a, [$014E]               ; expected sum (big endian in the header)
    ld b, a
    ld a, [$014F]
    ld c, a
    AT 9, 6
    ld hl, _AT
    call Hex16

MainLoop:
    call SumRom                 ; de = sum
    ld b, d
    ld c, e
    AT 9, 8
    ld hl, _AT
    call Hex16                  ; keeps bc

    ld a, [$014E]
    cp b
    jr nz, .fail
    ld a, [$014F]
    cp c
    jr nz, .fail
    ld hl, hPass
    jr .count
.fail:
    ld hl, hFail
.count:
    inc [hl]
    jr nz, .shown
    inc hl
    inc [hl]
.shown:
    ldh a, [hPass]
    ld c, a
    ldh a, [hPass + 1]
    ld b, a
    AT 9, 11
    ld hl, _AT
    call Hex16
    ldh a, [hFail]
    ld c, a
    ldh a, [hFail + 1]
    ld b, a
    AT 9, 13
    ld hl, _AT
    call Hex16
    jr MainLoop

; de = 16-bit sum of every byte in $0000-$7FFF except $014E-$014F
SumRom:
    ld hl, $0000
    ld de, 0
.loop:
    ld a, [hli]
    add e
    ld e, a
    jr nc, .nc
    inc d
.nc:
    ld a, h
    cp $80
    jr nz, .loop
    ld a, [$014E]               ; take the checksum bytes back out
    call .sub
    ld a, [$014F]
.sub:
    ld b, a
    ld a, e
    sub b
    ld e, a
    ret nc
    dec d
    ret

; copy $FF-terminated string de to hl (LCD off only)
PutStr:
    ld a, [de]
    cp $FF
    ret z
    ld [hli], a
    inc de
    jr PutStr

; write bc as 4 hex digits at hl, waiting for VRAM access each time
Hex16:
    ld a, b
    call Hex8
    ld a, c
Hex8:
    push af
    swap a
    call Nib
    pop af
Nib:
    and $0F
    inc a                       ; tile n+1 = hex digit n
    ld d, a
.w:
    ldh a, [rSTAT]
    and %10                     ; mode 2/3: VRAM busy
    jr nz, .w
    ld [hl], d
    inc hl
    ret

sTitle: db "MGB CART TEST", $FF
sWant:  db "WANT", $FF
sGot:   db "GOT", $FF
sPass:  db "PASS", $FF
sFail:  db "FAIL", $FF

; pseudo-random fill (xorshift32) for the rest of the 32 KB, so every address line changes the sum
SECTION "Fill", ROM0[$0800]
DEF X = $2545F491
REPT $8000 - $0800
    DEF X = X ^ (X << 13)
    DEF X = X ^ (X >>> 17)
    DEF X = X ^ (X << 5)
    db X & $FF
ENDR
