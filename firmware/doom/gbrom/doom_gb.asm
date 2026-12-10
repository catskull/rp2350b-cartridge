; Doom display ROM for the mGB cart: color on a CGB / Analogue Pocket in GBC mode, a line-doubled grayscale
; fallback on the DMG (see the DMG section at the end).
;
; The cart (RP2350) runs Doom and turns each frame into 160x144 2bpp Game Boy tiles. This ROM pulls the frames in
; over the cart bus with HBlank DMA and shows them, and sends the buttons back to the cart.
;
; Cart interface (firmware/doom/src/gb_cart.c):
;   $0000-$3FFF  this ROM. $3FF0 = number of the last frame the cart has finished (see $3000).
;                $3F80-$3FBF = the 8 CGB background palettes (the cart's color ramps), loaded at start.
;   $4000-$7FFF  two frame buffers: $4000 for even frame numbers, $6000 for odd ones. Each is 360 tiles x 16
;                bytes (tiles 0-239 = rows 0-11, then 240-359 = rows 12-17), then the 18 x 32 attribute map
;                (palette per tile, and the VRAM bank bit: frame n goes to VRAM bank n & 1), then at +$18C0 the
;                frame's 8 CGB palettes (64 bytes), loaded in the VBlank that shows it.
;   write $2000  buttons, 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down.
;   write $3000  request frame n (1-255, 0 skipped, 255 wraps to 2 so the parity keeps alternating): the cart
;                renders its latest Doom frame into buffer n & 1, then sets $3FF0 = n. The ROM requests n + 1
;                while it is still copying n, so the cart renders in parallel.
;
; Display: 360 unique tiles. Rows 0-11 use tiles $8000-$8EFF (LCDC.4 = 1); at line 96 LCDC.4 is cleared so rows
; 12-17 use tiles $9000-$977F. Double buffered with the two VRAM banks: map $9800 shows bank 0 tiles, map $9C00
; bank 1 tiles (attribute bit 3). A frame is copied into the hidden bank, then LCDC.3 flips the map in VBlank.
; Copy: 3 HDMA runs of 120 blocks (tiles) + 36 (attributes), one block per HBlank = 396 lines, so a new frame
; every 3 Game Boy frames.
;
; Sound: the cart plays Doom's sound and music on VIN, so the APU is on with VIN routed to both sides.

DEF rP1    EQU $FF00
DEF rIF    EQU $FF0F
DEF rNR50  EQU $FF24
DEF rNR51  EQU $FF25
DEF rNR52  EQU $FF26
DEF rLCDC  EQU $FF40
DEF rSTAT  EQU $FF41
DEF rSCY   EQU $FF42
DEF rSCX   EQU $FF43
DEF rLY    EQU $FF44
DEF rLYC   EQU $FF45
DEF rBGP   EQU $FF47
DEF rVBK   EQU $FF4F
DEF rHDMA1 EQU $FF51
DEF rHDMA2 EQU $FF52
DEF rHDMA3 EQU $FF53
DEF rHDMA4 EQU $FF54
DEF rHDMA5 EQU $FF55
DEF rBCPS  EQU $FF68
DEF rBCPD  EQU $FF69
DEF rIE    EQU $FFFF

DEF CART_READY EQU $3FF0
DEF CART_JOY   EQU $2000
DEF CART_REQ   EQU $3000
DEF CART_PAL   EQU $3F80

DEF SPLIT_LINE EQU 96                      ; first line drawn from the $9000 tiles
DEF LCDC_TOP   EQU %10010001               ; LCD on, tiles $8000, map $9800, BG on

SECTION "VBlank", ROM0[$0040]
    jp VBlank
SECTION "Stat", ROM0[$0048]
    jp Stat

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0

SECTION "Vars", HRAM
hLcdc:  ds 1                               ; LCDC for the top of the next frame (map select = shown bank)
hN:     ds 1                               ; frame being requested / copied
hVbl:   ds 1                               ; set by every VBlank
hJoy:   ds 1                               ; buttons last sent
hJoyAge: ds 1                              ; frames since they were last sent
hPalHi: ds 1                               ; CGB: high byte of the shown frame's palettes ($58C0 / $78C0)
hPalNew: ds 1                              ; CGB: load them in the next VBlank (with the map flip)
hCopying: ds 1                             ; DMG: a frame copy is in progress (or done, waiting to show)
hInVbl: ds 1                               ; DMG: this VBlank's once-only work is done

SECTION "Main", ROM0[$0150]

Start:
    di
    ld sp, $FFFE
    cp $11                                 ; A = $11 on a CGB (and the Pocket in GBC mode); else the DMG path
    jp nz, NoColor

    call LcdOff
    ; attributes (bank 1): map $9800 -> bank 0 tiles, map $9C00 -> bank 1 tiles; clear bank 1 tiles
    ld a, 1
    ldh [rVBK], a
    ld hl, $8000
    ld bc, $1800
    xor a
    call Fill
    ld hl, $9800
    ld bc, $0400
    xor a
    call Fill
    ld hl, $9C00
    ld bc, $0400
    ld a, %00001000
    call Fill
    ; bank 0: clear the tiles, then both maps get the same tile numbers
    xor a
    ldh [rVBK], a
    ld hl, $8000
    ld bc, $1800
    xor a
    call Fill
    ld hl, $9800
    call MakeMap
    ld hl, $9C00
    call MakeMap

    ; the cart's 8 palettes
    ld a, $80
    ldh [rBCPS], a
    ld hl, CART_PAL
    ld b, 64
.pal:
    ld a, [hli]
    ldh [rBCPD], a
    dec b
    jr nz, .pal

    ; sound: APU on, VIN to both sides at full volume, no Game Boy channels
    ld a, $80
    ldh [rNR52], a
    xor a
    ldh [rNR51], a
    ld a, $FF
    ldh [rNR50], a

    xor a
    ldh [rSCX], a
    ldh [rSCY], a
    ldh [hN], a
    ldh [hVbl], a
    ldh [hJoy], a
    ldh [hJoyAge], a
    ldh [hPalNew], a
    ld [CART_JOY], a
    ld a, SPLIT_LINE - 1
    ldh [rLYC], a
    ld a, %01000000                        ; STAT interrupt on LY = LYC
    ldh [rSTAT], a
    ld a, LCDC_TOP
    ldh [hLcdc], a
    ldh [rLCDC], a
    xor a
    ldh [rIF], a
    ld a, %00000011                        ; VBlank, STAT
    ldh [rIE], a
    ei

    call Request                           ; frame 1
MainLoop:
.ready:                                    ; wait for the cart to finish frame hN
    ld a, [CART_READY]
    ld b, a
    ldh a, [hN]
    cp b
    jr nz, .ready

    ldh a, [hN]                            ; frame n: VRAM bank n & 1 (the one not on screen)
    and 1
    ldh [rVBK], a
    swap a                                 ; buffer n & 1: $4000 (even) or $6000 (odd)
    add a
    add $40
    ld h, a
    ld l, 0
    push hl
    ld de, $8000
    ld c, 120 - 1
    call Hdma                              ; tiles 0-119
    pop hl
    push hl
    ld bc, $0780
    add hl, bc
    ld de, $8780
    ld c, 120 - 1
    call Hdma                              ; tiles 120-239
    ldh a, [hN]
    ld b, a                                ; (Request changes hN)
    push bc
    call Request                           ; the cart renders the next frame while the rest copies
    pop bc
    pop hl
    push hl
    push bc
    ld bc, $0F00
    add hl, bc
    ld de, $9000
    ld c, 120 - 1
    call Hdma                              ; tiles 240-359
    pop bc
    pop hl
    ld a, 1                                ; attributes live in VRAM bank 1, in the map of frame n's bank
    ldh [rVBK], a
    push bc
    ld bc, $1680
    add hl, bc
    pop bc
    ld a, b
    and 1
    ld de, $9800
    jr z, .map
    ld de, $9C00
.map:
    ld c, 36 - 1
    call Hdma

    ld a, b                                ; its palettes: buffer + $18C0 ($58C0 even, $78C0 odd)
    and 1
    swap a
    add a
    add $58
    ldh [hPalHi], a
    ld a, b                                ; show it from the next VBlank
    and 1
    add a
    add a
    add a
    or LCDC_TOP
    ldh [hLcdc], a
    ld a, 1
    ldh [hPalNew], a                       ; with its palettes, in the same VBlank
    call WaitVbl
    jr MainLoop

; next frame number (1-255, skipping 0) -> hN, and ask the cart for it
Request:
    ldh a, [hN]
    inc a
    jr nz, .ok
    ld a, 2                                ; 255 -> 2: n & 1 must keep alternating
.ok:
    ldh [hN], a
    ld [CART_REQ], a
    ret

; HBlank DMA of c + 1 blocks of 16 bytes from hl to de in the current VRAM bank; returns when done
Hdma:
    ld a, h
    ldh [rHDMA1], a
    ld a, l
    ldh [rHDMA2], a
    ld a, d
    ldh [rHDMA3], a
    ld a, e
    ldh [rHDMA4], a
    ld a, c
    or $80
    ldh [rHDMA5], a
.wait:
    ldh a, [rHDMA5]                        ; $FF when finished
    inc a
    jr nz, .wait
    ret

WaitVbl:
    xor a
    ldh [hVbl], a
.w:
    ldh a, [hVbl]
    and a
    jr z, .w
    ret

; VBlank: top-of-frame LCDC (tile block + which map), then the buttons
VBlank:
    push af
    push bc
    ldh a, [hLcdc]
    ldh [rLCDC], a
    ldh a, [hPalNew]                       ; a new frame: its 8 palettes (64 bytes from the cart, ~270 cycles)
    and a
    jr z, .nopal
    xor a
    ldh [hPalNew], a
    push hl
    ldh a, [hPalHi]
    ld h, a
    ld l, $C0
    ld a, $80
    ldh [rBCPS], a
    ld c, LOW(rBCPD)
    ld b, 64
.pal:
    ld a, [hli]
    ldh [c], a
    dec b
    jr nz, .pal
    pop hl
.nopal:
    ld a, 1
    ldh [hVbl], a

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
    cpl
    and $0F
    or b
    ld b, a
    ld a, $30
    ldh [rP1], a
    ldh a, [hJoyAge]                       ; send on change, and every 16 frames anyway
    inc a
    ldh [hJoyAge], a
    and $0F
    jr z, .send
    ldh a, [hJoy]
    cp b
    jr z, .done
.send:
    ld a, b
    ldh [hJoy], a
    ld [CART_JOY], a
.done:
    pop bc
    pop af
    reti

; line SPLIT_LINE - 1: once its pixels are drawn (mode 3 -> 0), switch to the $9000 tile block
Stat:
    push af
.m3:
    ldh a, [rSTAT]
    and 3
    cp 3
    jr nz, .m3
.m0:
    ldh a, [rSTAT]
    and 3
    jr nz, .m0
    ldh a, [rLCDC]
    res 4, a
    ldh [rLCDC], a
    pop af
    reti

; tile numbers for a 20x18 map at hl: rows 0-11 = 0-239, rows 12-17 = 0-119
MakeMap:
    ld c, 0                                ; tile number
    ld d, 18                               ; rows left
.row:
    ld b, 20
.col:
    ld a, c
    ld [hli], a
    inc c
    dec b
    jr nz, .col
    ld a, d
    cp 18 - 11                             ; row 11 just done: restart numbering
    jr nz, .next
    ld c, 0
.next:
    push bc
    ld bc, 12                              ; to the next 32-wide map row
    add hl, bc
    pop bc
    dec d
    jr nz, .row
    ret

LcdOff:
    ldh a, [rLCDC]
    bit 7, a
    ret z
.vbl:
    ldh a, [rLY]
    cp 144
    jr c, .vbl
    xor a
    ldh [rLCDC], a
    ret

; bc bytes of a at hl
Fill:
    ld e, a
.loop:
    ld a, e
    ld [hli], a
    dec bc
    ld a, b
    or c
    jr nz, .loop
    ret

; ---------------------------------------------------------------- DMG
; No HDMA, VRAM banks or palettes, so: 160x72 grayscale frames (180 tiles, 2880 bytes), each line shown twice by
; moving SCY in every HBlank (bg line = LY / 2), copied by the CPU with the stack pointer aimed at the cart (pop
; reads 2 bytes in 3 cycles): 10 bytes in each HBlank + mode 2 window, and bursts through VBlank. Double
; buffered: frame A = tiles $8000-$8B3F (LCDC.4 = 1, map $9800), frame B = $8CC0-$97FF (LCDC.4 = 0, map $9C00).
; Frame n goes to A if n is even, B if odd. Interrupts stay off; everything is polled and inline (SP is busy).

DEF LCDC_A EQU %10010001                   ; tiles $8000, map $9800
DEF LCDC_B EQU %10001001                   ; tiles $8800 (signed), map $9C00
DEF CART_REQ_DMG EQU $3100

MACRO BURST5                               ; 5 x (pop + 2 writes) = 10 bytes, 45 cycles
    REPT 5
    pop de
    ld a, e
    ld [hli], a
    ld a, d
    ld [hli], a
    ENDR
ENDM

NoColor:
    xor a
    ldh [rIE], a
    call LcdOff
    ld hl, $8000                           ; clear tiles and both maps
    ld bc, $2000
    xor a
    call Fill
    ld hl, $9800                           ; map A: rows 0-8 = tiles 0-179
    ld c, 0
    ld d, 9
.rowa:
    ld b, 20
.cola:
    ld a, c
    ld [hli], a
    inc c
    dec b
    jr nz, .cola
    ld a, l
    add 12
    ld l, a
    jr nc, .nca
    inc h
.nca:
    dec d
    jr nz, .rowa
    ld hl, $9C00                           ; map B: tile t at $8CC0 + 16t = index 204 + t (t < 52), t - 52 after
    ld c, 204
    ld d, 9
.rowb:
    ld b, 20
.colb:
    ld a, c
    ld [hli], a
    inc c                                  ; 255 -> 0 at t = 52
    dec b
    jr nz, .colb
    ld a, l
    add 12
    ld l, a
    jr nc, .ncb
    inc h
.ncb:
    dec d
    jr nz, .rowb

    ld a, %00011011                        ; color index = brightness: 0 black .. 3 white
    ldh [rBGP], a
    ld a, $80
    ldh [rNR52], a
    xor a
    ldh [rNR51], a
    ld a, $FF
    ldh [rNR50], a
    xor a
    ldh [rSCX], a
    ldh [rSCY], a
    ldh [hJoy], a
    ldh [hCopying], a
    ldh [hInVbl], a
    ld [CART_JOY], a
    ld a, 1                                ; ask for frame 1
    ldh [hN], a
    ld [CART_REQ_DMG], a
    ld bc, 0                               ; bc = bursts left in the current copy
    ld a, LCDC_A
    ldh [rLCDC], a

DmgLoop:
.w3:                                       ; wait for mode 3 (or VBlank)
    ldh a, [rSTAT]
    and 3
    cp 3
    jr z, .w0
    cp 1
    jr nz, .w3
    jp DmgVblank
.w0:                                       ; HBlank of line L: SCY for line L + 1 = -((L + 2) / 2)
    ldh a, [rSTAT]
    and 3
    jr nz, .w0
    ldh a, [rLY]
    add 2
    srl a
    cpl
    inc a
    ldh [rSCY], a
    ld a, b                                ; the last write lands ~68 cycles after HBlank starts, inside the
    or c                                   ; ~71 cycles before the next line's mode 3
    jr z, .idle
    BURST5
    dec bc
.idle:
    xor a
    ldh [hInVbl], a
    jp DmgLoop

DmgVblank:
    ldh a, [hInVbl]                        ; once per VBlank
    and a
    jp nz, .copy
    inc a
    ldh [hInVbl], a
    xor a
    ldh [rSCY], a
    ldh a, [hCopying]                      ; a finished copy: show it
    and a
    jr z, .joy
    ld a, b
    or c
    jr nz, .joy
    ldh a, [hLcdc]
    ldh [rLCDC], a
    xor a
    ldh [hCopying], a
.joy:
    ld a, $20
    ldh [rP1], a
    ldh a, [rP1]
    ldh a, [rP1]
    cpl
    and $0F
    swap a
    ld d, a
    ld a, $10
    ldh [rP1], a
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    ldh a, [rP1]
    cpl
    and $0F
    or d
    ld d, a
    ld a, $30
    ldh [rP1], a
    ldh a, [hJoy]
    cp d
    jr z, .start
    ld a, d
    ldh [hJoy], a
    ld [CART_JOY], a
.start:                                    ; idle and the cart has frame n: start copying it
    ldh a, [hCopying]
    and a
    jr nz, .copy
    ld a, [CART_READY]
    ld d, a
    ldh a, [hN]
    cp d
    jr nz, .copy
    and 1
    ld d, a
    ld a, LCDC_A
    jr z, .la
    ld a, LCDC_B
.la:
    ldh [hLcdc], a
    ld a, d                                ; source: $4000 (even) / $6000 (odd)
    swap a
    add a
    add $40
    ld h, a
    ld l, 0
    ld sp, hl
    ld hl, $8000
    ld a, d
    and a
    jr z, .da
    ld hl, $8CC0
.da:
    ld bc, 2880 / 10
    ld a, 1
    ldh [hCopying], a
    ldh a, [hN]                            ; ask for the next one now: the cart renders it meanwhile
    inc a
    jr nz, .rq
    ld a, 2
.rq:
    ldh [hN], a
    ld [CART_REQ_DMG], a
.copy:                                     ; bursts through VBlank (lines 144-152)
    ldh a, [rLY]
    sub 144
    cp 9
    jp nc, DmgLoop
    ld a, b
    or c
    jp z, DmgLoop
    BURST5
    dec bc
    jp .copy
