; Native display ROM for the mGB cart emulator: the real Game Boy draws the emulated game itself.
;
; The cart (firmware/emu/main.c) runs the game in an emulator and, for every emulated frame, writes a small
; Game Boy program into cart memory that makes this Game Boy's video state match: the VRAM bytes that changed,
; the sprites (OAM DMA from the cart), the LCD / scroll / palette registers, and one STAT handler per scanline
; where the game changed a register mid-frame (a status bar, a window, a wave). This ROM only provides the
; frame: it calls the cart's program in VBlank and jumps to the cart's handler on each LY = LYC interrupt.
; DMG-only header: a CGB / Pocket runs it in DMG compatibility mode, like the original cartridge.
;
; Cart interface (all cart memory below is served from the RP2350's RAM and rewritten by it):
;   $0000-$0FFF  this code
;   $1000-$2FFF  the emulated VRAM ($8000-$9FFF), for a full copy (Bulk)
;   $3E00-$3E9F  the emulated OAM (OAM DMA source)
;   $3FF0        number of the newest frame program ready (1-255, wraps)
;   $4000/$6000  frame programs: frame n is at $4000 + (n & 1) * $2000 (even $4000, odd $6000):
;                  +0  jp full     VRAM changes, OAM DMA, then the registers (call in the VBlank that shows n)
;                  +3  jp restart  only the registers and the line handlers (repeat frame n: cart was late)
;                the line handlers start by waiting for HBlank, write registers, point hEvt / LYC at the next
;                handler and reti (the STAT entry pushed af and hl).
;   write $2000  buttons, 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down (on change and
;                every 16 frames)
;   write $3000  n: frame program n has run; the cart emulates the next frame and writes program n + 1
;                (repeated in every VBlank while n + 1 is not ready)
;
; Fixed addresses the cart's programs use: Bulk = $0200, DmaRun = $FF80, hEvt = $FF90 / $FF91.
; Sound: the cart plays the game's sound on VIN, so the APU is on with VIN routed to both sides.

DEF rP1    EQU $FF00
DEF rIF    EQU $FF0F
DEF rNR50  EQU $FF24
DEF rNR51  EQU $FF25
DEF rNR52  EQU $FF26
DEF rLCDC  EQU $FF40
DEF rSTAT  EQU $FF41
DEF rLY    EQU $FF44
DEF rLYC   EQU $FF45
DEF rIE    EQU $FFFF

DEF CART_READY EQU $3FF0
DEF CART_JOY   EQU $2000
DEF CART_ACK   EQU $3000
DEF SNAPSHOT   EQU $1000

DEF DmaRun EQU $FF80                       ; HRAM: OAM DMA (a = source page) and wait, 8 bytes
DEF hEvtLo EQU $FF90                       ; next line handler
DEF hEvtHi EQU $FF91
DEF hN     EQU $FF92                       ; frame program now shown (0 = none yet)
DEF hJoy   EQU $FF93
DEF hSend  EQU $FF94
DEF hFrame EQU $FF95

SECTION "VBlank", ROM0[$0040]
    jp VBlank

SECTION "Stat", ROM0[$0048]                ; 9 bytes: runs into the (unused) timer vector
    push af
    push hl
    ldh a, [hEvtLo]
    ld l, a
    ldh a, [hEvtHi]
    ld h, a
    jp hl

SECTION "Header", ROM0[$0100]
    nop
    jp Start
    ds $0150 - @, 0

SECTION "Bulk", ROM0[$0200]
; LCD off, then the whole emulated VRAM from the cart ($1000-$2FFF -> $8000-$9FFF), ~5 cycles a byte.
; Called from a frame program in VBlank; the program turns the LCD back on with the frame's LCDC.
Bulk:
    xor a
    ldh [rLCDC], a
    ld hl, SNAPSHOT
    ld de, $8000
.loop:
    REPT 16
    ld a, [hli]
    ld [de], a
    inc e
    ENDR
    jr nz, .loop                           ; e wrapped: next 256 bytes
    inc d
    ld a, d
    cp $A0
    jr nz, .loop
    ret

NoEvent:                                   ; line handler when there is none
    pop hl
    pop af
    reti

DmaCode:                                   ; copied to DmaRun
    ldh [$FF46], a
    ld a, 40
.w: dec a
    jr nz, .w
    ret
DmaCodeEnd:

Start:
    di
    ld sp, $FFFE
    ld a, $80                              ; APU on, VIN to both sides, no channels of its own
    ldh [rNR52], a
    xor a
    ldh [rNR51], a
    ld a, $FF
    ldh [rNR50], a

    ld hl, DmaRun
    ld de, DmaCode
    ld c, DmaCodeEnd - DmaCode
.dma:
    ld a, [de]
    inc de
    ld [hli], a
    dec c
    jr nz, .dma

    xor a
    ldh [hN], a
    ldh [hJoy], a
    ldh [hFrame], a
    ld a, 1
    ldh [hSend], a
    ld a, LOW(NoEvent)
    ldh [hEvtLo], a
    ld a, HIGH(NoEvent)
    ldh [hEvtHi], a
    ld a, $FF                              ; no line handler yet
    ldh [rLYC], a

.vbl:                                      ; blank screen until the first frame program
    ldh a, [rLY]
    cp 144
    jr c, .vbl
    ld a, $80
    ldh [rLCDC], a
    ld a, %01000000                        ; STAT interrupt on LY = LYC
    ldh [rSTAT], a
    xor a
    ldh [rIF], a
    ld a, %00000011                        ; VBlank, STAT
    ldh [rIE], a
    xor a
    ld [CART_ACK], a                       ; "frame 0 done": the cart prepares frame 1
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

; a = buttons, 1 = pressed
ReadJoy:
    ld a, $20
    ldh [rP1], a
    ldh a, [rP1]
    ldh a, [rP1]
    cpl
    and $0F
    swap a
    ld b, a
    ld a, $10
    ldh [rP1], a
    REPT 6
    ldh a, [rP1]
    ENDR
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
    ld a, [CART_READY]
    ld b, a
    ldh a, [hN]
    inc a
    cp b
    jr nz, .repeat
    ldh [hN], a                       ; a new frame program: run it all
    rra
    jr c, .odd
    call $4000
    jr .ack
.odd:
    call $6000
.ack:
    ldh a, [hN]
    ld [CART_ACK], a
    jr .out
.repeat:                                   ; the cart isn't ready: show the current frame again
    ldh a, [hN]
    ld [CART_ACK], a                       ; (again: in case the cart missed it; it ignores repeats)
    and a
    jr z, .out
    rra
    jr c, .rodd
    call $4003
    jr .out
.rodd:
    call $6003
.out:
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
