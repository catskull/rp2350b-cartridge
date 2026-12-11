; Doom display ROM for the mGB cart: hi-color on a CGB / Analogue Pocket in GBC mode, a line-doubled grayscale
; fallback on the DMG (see the DMG section at the end).
;
; The cart (RP2350) runs Doom and turns each frame into 160x144 2bpp Game Boy tiles plus palettes. This ROM copies
; the frames in over the cart bus and shows them, and sends the buttons back to the cart.
;
; Hi-color (CGB): the CPU runs in double speed and rewrites palettes 0-2 (24 bytes) in every HBlank, so every
; line has its own 3 palettes: the cart groups each tile row's 20 tiles into 3 channels and picks, per line and
; channel, 4 colors for those ~53 pixels. Each HBlank also carries one HBlank-DMA block (16 bytes) of the next
; frame (128 lines), and VBlank 70 GDMA blocks: a frame (396 blocks) is copied in 2 Game Boy frames (~30 fps).
; Copy of frame n (into the hidden VRAM bank n & 1):
;   VBlank 1: attributes (36 blocks) + tiles 0-33 by GDMA; HBlank DMA of tiles 34-161 (lines 0-127)
;   VBlank 2: tiles 162-231 by GDMA; HBlank DMA of tiles 232-359 (lines 0-127)
;   VBlank 3: flip to frame n (map + its palettes), request frame n + 2, start frame n + 1's VBlank 1
; (70 GDMA blocks a VBlank, ~560 us: VBlank 3 has the flip too, and line 0's palettes must be in before line 0.
; An HBlank DMA is at most 128 blocks.)
; No interrupts: everything is polled, HBlanks too (halt would skip the HBlank DMA block due meanwhile).
;
; Cart interface (firmware/doom/src/gb_cart.c):
;   $0000-$0FFF  this ROM. $3FF0 = number of the last frame the cart has finished (see $3000).
;                $3F80-$3FBF = 8 CGB background palettes, loaded at start (gray until the first frame).
;   $1000/$4000  hi-color frame n & 1: 360 tiles x 16 bytes (tiles 0-239 = rows 0-11, then 240-359 = rows
;                12-17), at +$1680 the 18 x 32 attribute map (palette 0-2; VRAM bank bit: VRAM bank n & 1),
;                at +$18C0 the address of the frame's line palettes (2 bytes), at +$18C2 the frame number n
;                (written last: the frame is there). The line palettes (24 bytes a line, 144 lines) are in one
;                of 3 buffers ($2900, $5900, $6700), read during display.
;   $4000/$6000  DMG frame buffers (see the DMG section).
;   write $2000  buttons, 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down.
;   write $3000  request frame n (1-255, 0 skipped, 255 wraps to 2 so the parity keeps alternating). CGB: frames
;                are requested two ahead (n + 2 when n goes on screen); the cart writes them in order.
;   write $38xx  diagnostics: $3800 = KEY1 after the speed switch, $3801 = lines with late palette writes.
;
; Display: 360 unique tiles, tile t at $8000 + 16t. Rows 0-11 use tiles 0-239 (LCDC.4 = 1); at line 96 LCDC.4 is
; cleared so rows 12-17 reach 240-255 at $8F00 and 256-359 at $9000 (see MakeMap). Double buffered with the two VRAM banks: map $9800 shows bank 0 tiles, map $9C00
; bank 1 tiles (attribute bit 3). A frame is copied into the hidden bank, then LCDC.3 flips the map in VBlank.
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
DEF rKEY1  EQU $FF4D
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
DEF CART_DIAG  EQU $3800                   ; write $38xx: diagnostics (A0-A7 say what, data = value)

DEF HC_BUF0    EQU $1000                   ; hi-color buffers (even / odd frames)
DEF HC_BUF1    EQU $4000
DEF HC_ATTR    EQU $1680
DEF HC_PALPTR  EQU $18C0                   ; (2 bytes) the frame's line palettes
DEF HC_TAG     EQU $18C2                   ; the frame number, once it is there
DEF PAL_BYTES  EQU 24                      ; palettes 0-2, each line

DEF SPLIT_LINE EQU 96                      ; first line drawn from the $9000 tiles
DEF LCDC_TOP   EQU %10010001               ; LCD on, tiles $8000, map $9800, BG on

SECTION "VBlank", ROM0[$0040]
    reti
SECTION "Stat", ROM0[$0048]
    reti

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0

SECTION "Vars", HRAM
hLcdc:  ds 1                               ; LCDC for the top of the frame (map select = shown bank)
hN:     ds 1                               ; frame being requested (DMG) / copied (CGB)
hReq:   ds 1                               ; CGB: last frame requested
hJoy:   ds 1                               ; buttons last sent
hJoyAge: ds 1                              ; frames since they were last sent
hStep:  ds 1                               ; CGB: copy step of frame hN (0 = waiting for the cart)
hSrc:   ds 1                               ; CGB: high byte of frame hN's buffer
hPalLo: ds 1                               ; CGB: the shown frame's line palettes
hPalHi: ds 1
hLate:  ds 1                               ; CGB: lines this frame whose palette writes ran into mode 3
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

    ld a, $80                              ; the cart's 8 palettes (gray until the first frame)
    ldh [rBCPS], a
    ld hl, CART_PAL
    ld b, 64
.pal:
    ld a, [hli]
    ldh [rBCPD], a
    dec b
    jr nz, .pal

    ld a, $80                              ; sound: APU on, VIN to both sides, no Game Boy channels
    ldh [rNR52], a
    xor a
    ldh [rNR51], a
    ld a, $FF
    ldh [rNR50], a

    xor a                                  ; double speed (palette writes for 4 palettes fit an HBlank)
    ldh [rIE], a
    ld a, $30
    ldh [rP1], a
    ld a, 1
    ldh [rKEY1], a
    stop
    ldh a, [rKEY1]                         ; diagnostics: speed (bit 7 = double)
    ld [CART_DIAG + 0], a

    xor a
    ldh [rSCX], a
    ldh [rSCY], a
    ldh [hN], a
    ldh [hJoy], a
    ldh [hJoyAge], a
    ldh [hStep], a
    ld [CART_JOY], a
    ld a, LOW(CART_PAL)                    ; nothing shown yet: any 24 x 144 bytes will do (the screen is blank)
    ldh [hPalLo], a
    ld a, HIGH(CART_PAL) - $10
    ldh [hPalHi], a
    xor a
    ldh [hReq], a
    xor a                                  ; no interrupts: HBlanks are polled (see WaitHblank)
    ldh [rSTAT], a
    ldh [rIE], a
    ld a, LCDC_TOP
    ldh [hLcdc], a
    ldh [rLCDC], a
    call Request                           ; frames 1 and 2
    call Request
    ld a, 1
    ldh [hN], a                            ; copy frame 1 first

; ---- one Game Boy frame: VBlank work, then 143 HBlanks of palette writes
Frame:
.vbl:
    ldh a, [rSTAT]
    and 3
    cp 1
    jr nz, .vbl
    ldh a, [rHDMA5]                        ; diagnostics: HBlank DMA left at VBlank ($FF = done)
    ld [CART_DIAG + 3], a
    ldh a, [hLate]                         ; diagnostics: the last frame's late lines
    ld [CART_DIAG + 1], a
    xor a
    ldh [hLate], a
    call CopyStep                          ; 100 GDMA blocks of a frame (~800 us), maybe the flip, HBlank DMA
    call Joypad

    ldh a, [hPalLo]                        ; line 0's palettes, and the top-of-frame LCDC
    ld l, a
    ldh a, [hPalHi]
    ld h, a
    ld c, LOW(rBCPD)
    ld a, $80
    ldh [rBCPS], a
    REPT PAL_BYTES
    ld a, [hli]
    ldh [c], a
    ENDR
    ldh a, [rLY]                           ; diagnostics: the line the VBlank work ended on (144-153 = in time)
    ld [CART_DIAG + 2], a
    ldh a, [hLcdc]
    ldh [rLCDC], a
    res 4, a
    ld d, a                                ; LCDC from line 96 on

    ld a, $80                              ; (line 0's writes ended in VBlank: index back to 0)
    ldh [rBCPS], a
    ld b, SPLIT_LINE - 1                   ; HBlanks of lines 0-94: palettes of lines 1-95
.top:
    call LinePalettes
    dec b
    jr nz, .top
    call WaitHblank                        ; HBlank of line 95: the lower tile block, then line 96's palettes
    ld a, d
    ldh [rLCDC], a
    REPT PAL_BYTES
    ld a, [hli]
    ldh [c], a
    ENDR
    ld a, $80
    ldh [rBCPS], a
    ld b, 143 - SPLIT_LINE                 ; HBlanks of lines 96-142: palettes of lines 97-143
.bottom:
    call LinePalettes
    dec b
    jr nz, .bottom
    jp Frame

; Waits for the next HBlank, then writes palettes 0-2 (24 bytes from hl). Window: HBlank + OAM scan = 142
; double-speed cycles; this takes the polling latency (<= 10), the HBlank DMA block (16) and 96.
LinePalettes:
    call WaitHblank
    REPT PAL_BYTES
    ld a, [hli]
    ldh [c], a
    ENDR
    ld a, $80                              ; index back to palette 0 for the next line, while still in mode 2
    ldh [rBCPS], a                         ; (a write during mode 3 may not take)
    ldh a, [rSTAT]                         ; already drawing (mode 3)? the index reset may have been lost
    and 3
    cp 3
    ret nz
    ldh a, [hLate]
    inc a
    ldh [hLate], a
    ret

; Copy steps (see the top): hStep 0 = frame hN not there yet, 1 = VBlank 1 next, 2 = VBlank 2 next,
; 3 = flip next (then straight on to the next frame's VBlank 1, if it is there).
CopyStep:
    ldh a, [hStep]
    cp 3
    jr nz, .notflip
    ldh a, [hN]                            ; flip to frame n: its map, and its line palettes
    and 1
    add a
    add a
    add a
    or LCDC_TOP
    ldh [hLcdc], a
    ldh a, [hSrc]
    add HIGH(HC_PALPTR)
    ld h, a
    ld l, LOW(HC_PALPTR)
    ld a, [hli]
    ldh [hPalLo], a
    ld a, [hl]
    ldh [hPalHi], a
    call Request                           ; n + 2: the buffers of frame n - 1 are free now
    ldh a, [hN]                            ; on to frame n + 1
    inc a
    jr nz, .nz
    ld a, 2
.nz:
    ldh [hN], a
    xor a
    ldh [hStep], a
.notflip:
    ldh a, [hStep]
    and a
    jr nz, .go
    ldh a, [hN]                            ; waiting: has the cart written frame hN?
    and 1
    ld a, HIGH(HC_BUF0)
    jr z, .even
    ld a, HIGH(HC_BUF1)
.even:
    ldh [hSrc], a
    ld h, a
    ld l, LOW(HC_TAG)
    add HIGH(HC_TAG)
    ld h, a
    ldh a, [hN]
    cp [hl]
    ret nz
    ld a, 1
    ldh [hStep], a
.go:
    ldh a, [hSrc]
    ld h, a
    ldh a, [hStep]
    cp 2
    jr z, .s2
    ld a, 1                                ; VBlank 1: attributes -> bank 1, the map of frame n's bank
    ldh [rVBK], a
    ld a, h
    add HIGH(HC_ATTR)
    ld h, a
    ld l, LOW(HC_ATTR)
    ldh a, [hN]
    and 1
    ld de, $9800
    jr z, .map
    ld de, $9C00
.map:
    ld c, 36
    call Gdma
    ldh a, [hN]                            ; tiles: VRAM bank n & 1, tile t at $8000 + 16t
    and 1
    ldh [rVBK], a
    ldh a, [hSrc]
    ld h, a
    ld l, 0
    ld de, $8000
    ld c, 34                               ; tiles 0-33
    call Gdma
    ldh a, [hSrc]
    add $02
    ld h, a
    ld l, $20
    ld de, $8220
    ld c, 128                              ; tiles 34-161, one block each HBlank (lines 0-127)
    call Hdma
    jr .next
.s2:
    ldh a, [hN]
    and 1
    ldh [rVBK], a
    ld a, h
    add $0A
    ld h, a
    ld l, $20
    ld de, $8A20
    ld c, 70                               ; tiles 162-231
    call Gdma
    ldh a, [hSrc]
    add $0E
    ld h, a
    ld l, $80
    ld de, $8E80
    ld c, 128                              ; tiles 232-359, one block each HBlank (lines 0-127)
    call Hdma
.next:
    ld hl, hStep
    inc [hl]
    ret

; Returns at the start of the next HBlank: waits for mode 3 (this line's drawing), then mode 0. Polled, not halt:
; an HBlank DMA block due while the CPU is halted is skipped, not delayed.
WaitHblank:
.m3:
    ldh a, [rSTAT]
    and 3
    cp 3
    jr nz, .m3
.m0:
    ldh a, [rSTAT]
    and 3
    jr nz, .m0
    ret

; HBlank DMA of c blocks (at most 128: the length field is 7 bits) from hl to de: one block at the start of each
; HBlank from the next one on
Hdma:
    ld a, h
    ldh [rHDMA1], a
    ld a, l
    ldh [rHDMA2], a
    ld a, d
    ldh [rHDMA3], a
    ld a, e
    ldh [rHDMA4], a
    dec c
    ld a, c
    or $80
    ldh [rHDMA5], a
    ret

; General-purpose DMA of c blocks of 16 bytes from hl to de (CPU paused meanwhile: 8 us a block)
Gdma:
    ld a, h
    ldh [rHDMA1], a
    ld a, l
    ldh [rHDMA2], a
    ld a, d
    ldh [rHDMA3], a
    ld a, e
    ldh [rHDMA4], a
    dec c
    ld a, c
    ldh [rHDMA5], a
    ret

; CGB: next frame number (1-255, skipping 0) -> hReq, and ask the cart for it
Request:
    ldh a, [hReq]
    inc a
    jr nz, .ok
    ld a, 2                                ; 255 -> 2: n & 1 must keep alternating
.ok:
    ldh [hReq], a
    ld [CART_REQ], a
    ret

; buttons -> the cart, on change and every 16 frames
Joypad:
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
    ldh a, [hJoyAge]
    inc a
    ldh [hJoyAge], a
    and $0F
    jr z, .send
    ldh a, [hJoy]
    cp b
    ret z
.send:
    ld a, b
    ldh [hJoy], a
    ld [CART_JOY], a
    ret

; tile numbers for a 20x18 map at hl: 0-255, then 0-103. Tile t is at $8000 + 16t for all 360 (one block): rows
; 0-11 with LCDC.4 = 1 reach 0-239 there; rows 12-17 with LCDC.4 = 0 reach 240-255 at $8F00 (signed -16..-1) and
; 256-359 at $9000 (0-103)
MakeMap:
    ld c, 0                                ; tile number
    ld d, 18                               ; rows left
.row:
    ld b, 20
.col:
    ld a, c
    ld [hli], a
    inc c                                  ; (wraps after 255: rows 12-17 use 240-255, then 0-103)
    dec b
    jr nz, .col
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
