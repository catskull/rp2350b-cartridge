; Gamepad ROM for the mGB cart: the Game Boy as a USB controller + speaker (firmware/gamepad).
;
; The cart (RP2350) does the USB side and draws the screen as text; this ROM only shows it and sends the buttons.
; Runs on a DMG, and on a CGB / Analogue Pocket (one CGB palette).
;
; Cart interface (firmware/gamepad/main.c):
;   $0000-$3FFF  this ROM, served from cart RAM. $3C00-$3D67: the screen, 18 rows x 20 tile numbers, kept up
;                to date by the cart (tile n: see mktiles.py; ASCII glyphs, bit 7 = inverted).
;   write $2000  buttons, 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down.
;                Sent whenever they change (the main loop polls the joypad continuously), and every 16 frames.
;
; Display: tiles at $8000 (LCDC.4 = 1), map $9800. Each VBlank copies a third of the screen (6 rows) from the
; cart, so the whole screen follows the cart every 3 frames.
;
; Sound: the cart plays the USB audio on VIN, so the APU is on with VIN routed to both sides (NR50 = $FF).

DEF rP1    EQU $FF00
DEF rNR50  EQU $FF24
DEF rNR51  EQU $FF25
DEF rNR52  EQU $FF26
DEF rLCDC  EQU $FF40
DEF rSCY   EQU $FF42
DEF rSCX   EQU $FF43
DEF rLY    EQU $FF44
DEF rBGP   EQU $FF47
DEF rVBK   EQU $FF4F
DEF rBCPS  EQU $FF68
DEF rBCPD  EQU $FF69
DEF rIF    EQU $FF0F
DEF rIE    EQU $FFFF

DEF CART_JOY    EQU $2000
DEF CART_SCREEN EQU $3C00
DEF MAP         EQU $9800
DEF ROWS_PER_VBL EQU 6

SECTION "VBlank", ROM0[$0040]
    jp VBlank

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0

SECTION "Vars", HRAM
hJoy:    ds 1                              ; buttons last sent
hSend:   ds 1                              ; set by VBlank every 16 frames: send even if unchanged
hFrame:  ds 1
hThird:  ds 1                              ; which third of the screen the next VBlank copies
hModel:  ds 1                              ; A at boot: $11 = CGB

SECTION "Main", ROM0[$0150]

Start:
    di
    ld sp, $FFFE
    ldh [hModel], a                        ; A = $11 on a CGB (and the Pocket in GBC mode)

    ld a, $80                              ; APU on, VIN to both sides, no channels
    ldh [rNR52], a
    xor a
    ldh [rNR51], a
    ld a, $FF
    ldh [rNR50], a

.vbl:
    ldh a, [rLY]
    cp 144
    jr c, .vbl
    xor a
    ldh [rLCDC], a

    ld hl, $8000                           ; the 256 tiles
    ld de, Tiles
    ld bc, TilesEnd - Tiles
.tiles:
    ld a, [de]
    inc de
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .tiles

    ld hl, $9800                           ; map: blank
    ld bc, $400
.map:
    ld a, 32                               ; space
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .map

    ldh a, [hModel]
    cp $11
    jr nz, .dmg
    ld a, 1                                ; CGB: attributes all palette 0, bank 0
    ldh [rVBK], a
    ld hl, $9800
    ld bc, $400
.attr:
    xor a
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .attr
    xor a
    ldh [rVBK], a
    ld a, $80                              ; palette 0, auto-increment
    ldh [rBCPS], a
    ld hl, Palette
    ld c, 8
.pal:
    ld a, [hli]
    ldh [rBCPD], a
    dec c
    jr nz, .pal
.dmg:

    xor a                                  ; the whole screen once, then a third per frame
    ldh [hThird], a
    call CopyThird
    call CopyThird
    call CopyThird

    xor a
    ldh [rSCX], a
    ldh [rSCY], a
    ldh [hJoy], a
    ldh [hFrame], a
    ld a, 1
    ldh [hSend], a
    ld a, %11100100
    ldh [rBGP], a
    ld a, %10010001                        ; LCD on, tiles $8000, map $9800, BG on
    ldh [rLCDC], a
    xor a
    ldh [rIF], a
    ld a, 1                                ; VBlank only
    ldh [rIE], a
    ei

Main:
    call ReadJoy
    ld b, a
    ldh a, [hJoy]
    cp b
    jr nz, .send
    ldh a, [hSend]
    and a
    jr z, Main
.send:
    xor a
    ldh [hSend], a
    ld a, b
    ldh [hJoy], a
    ld [CART_JOY], a
    jr Main

; a = buttons, 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down
ReadJoy:
    ld a, $20                              ; d-pad
    ldh [rP1], a
    ldh a, [rP1]
    ldh a, [rP1]
    cpl
    and $0F
    swap a
    ld b, a
    ld a, $10                              ; buttons
    ldh [rP1], a
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    cpl
    and $0F
    or b
    ld b, a
    ld a, $30
    ldh [rP1], a
    ld a, b
    ret

VBlank:
    push af
    push bc
    push de
    push hl
    call CopyThird
    ldh a, [hFrame]
    inc a
    ldh [hFrame], a
    and 15
    jr nz, .done
    inc a
    ldh [hSend], a
.done:
    pop hl
    pop de
    pop bc
    pop af
    reti

; Copies the next 6 screen rows from the cart to the map. ~650 M-cycles: fits in VBlank.
CopyThird:
    ldh a, [hThird]
    ld c, a
    inc a
    cp 3
    jr c, .t
    xor a
.t:
    ldh [hThird], a
    ld a, c                                ; source = CART_SCREEN + third * 120
    add a                                  ; *2
    add a                                  ; *4
    add a                                  ; *8
    ld l, a
    ld h, 0
    ld d, h
    ld e, l
    add hl, hl                             ; *16
    add hl, de                             ; *24
    ld d, h
    ld e, l
    add hl, hl                             ; *48
    add hl, hl                             ; *96
    add hl, de                             ; *120
    ld de, CART_SCREEN
    add hl, de
    ld de, MAP                             ; dest = MAP + third * 192
    ld a, c
    and a
    jr z, .go
    ld de, MAP + 192
    dec a
    jr z, .go
    ld de, MAP + 2 * 192
.go:
    ld b, ROWS_PER_VBL
.row:
    REPT 20
    ld a, [hli]
    ld [de], a
    inc e
    ENDR
    ld a, e                                ; next map row: +12
    add 12
    ld e, a
    adc d
    sub e
    ld d, a
    dec b
    jr nz, .row
    ret

Palette:                                   ; CGB BG palette 0: paper, light, accent, ink (RGB555)
    dw 29 | 30 << 5 | 26 << 10
    dw 20 | 22 << 5 | 18 << 10
    dw 4 | 18 << 5 | 12 << 10
    dw 3 | 4 << 5 | 9 << 10

SECTION "Tiles", ROM0[$1000]
Tiles:
    INCBIN "build/tiles.bin"
TilesEnd:

SECTION "Screen", ROM0[CART_SCREEN]
    ds 18 * 20, 32                          ; replaced by the cart
