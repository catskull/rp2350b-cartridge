// mGB cart Game Boy emulator: a Game Boy game runs on the RP2350 (Peanut-GB + minigb_apu), and the real Game
// Boy draws it natively, plays its sound (VIN) and sends its buttons.
//
// Display ("native mirroring", gbrom/native.asm): after each emulated frame the cart writes a small Game Boy
// program into cart memory that brings the real Game Boy's video state up to date: the VRAM bytes that changed
// since the last program (as ld hl / ld a / ld [hl+],a, within a VBlank cycle budget; the rest carries over to
// the next frame), the OAM (DMA from cart memory), the LCD / scroll / window / palette registers for line 0, and
// a STAT handler for each line where the game changed one of them mid-frame (taken from the emulator's
// per-line register values). When the game has its LCD off (loading) or a lot changed at once, the program
// turns the real LCD off and copies the whole VRAM instead. The real Game Boy runs program n in its VBlank and
// writes 3000 = n; the cart then emulates frame n + 1 and writes program n + 1: the emulator runs in lockstep
// with the real Game Boy's frames.
//
// Buttons: write 2xxx, same bit order as the emulated joypad (1 = pressed).
// Sound: the emulated APU at 32768 Hz (548 samples a frame), mixed to mono, on the VIN PWM with TPDF dither +
// noise shaping, paced by the wrap interrupt of an unused PWM slice whose rate is trimmed to the frame rate.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/vreg.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "hardware/structs/busctrl.h"
#include "gbbus.pio.h"

#include "minigb_apu.h"
static struct minigb_apu_ctx apu;
uint8_t audio_read(uint16_t addr) { return minigb_apu_audio_read(&apu, addr); }
void audio_write(uint16_t addr, uint8_t val) { minigb_apu_audio_write(&apu, addr, val); }
#include "peanut_gb.h"
#include "logo.h"                            // generated: gbrom/logo.txt -> boot_logo[48]

#define PIN_D0      16
#define PIN_WR      24
#define PIN_RST     28   // /RST sense
#define PIN_OE      29   // TXS0108E OE, 5.1k pull-down
#define PIN_RSTHOLD 30   // BSS138 gate: high = Game Boy held in reset
#define PIN_VINPWM  34
#define PIN_LED     39
#define PIN_VSENSE  44   // ADC4, cart VCC / 2

#define VCC_ON_MV  4400
#define VCC_OFF_MV 4200
#define VCC_OFF_MS 10

#define PACE_SLICE 11    // GPIO38/39: 39 is the LED (SIO), so this slice drives nothing

// ---------------------------------------------------------------- cart memory (served to the Game Boy)

// 0000-7FFF, all from RAM. gb_addr forms (0x2000 | k) << 16 | A15..A0 for A14 = 0, so this sits on a 64 KB
// boundary in the first 512 KB of RAM; 4000-7FFF is the (never switched) "bank" at gb_mem + 0x4000.
static uint8_t gb_mem[0x8000] __attribute__((aligned(0x10000)));
extern const uint8_t display_rom[0x4000];    // gbrom.S: gbrom/native.asm (its code is the first 4 KB)
extern const uint8_t game_rom[];             // gbrom.S: the game
extern const uint32_t game_rom_size;

// gbrom/native.asm interface
#define SNAP_ADDR   0x1000                   // emulated VRAM, for Bulk
#define CART_OAM_ADDR    0x3e00
#define READY_ADDR  0x3ff0
#define PROG_ADDR(n) (0x4000u + ((n) & 1u) * 0x2000u)
#define PROG_SIZE   0x2000
#define BULK_ADDR   0x0200
#define DMARUN_ADDR 0xff80
#define HEVT_LO     0x90                     // ldh offsets
#define HEVT_HI     0x91

#define BUS_PIO_ADDR pio1
#define BUS_PIO_DATA pio0
static const uint SM_ADDR = 0, SM_WR = 1, SM_DATA = 0, SM_OE = 1;

static int dma_b = -1;                       // its read address = the last byte the Game Boy read

static void bus_start(void) {
    PIO pa = BUS_PIO_ADDR, pd = BUS_PIO_DATA;
    uintptr_t base = (uintptr_t)gb_mem >> 16;
    hard_assert((base & ~7u) == 0x2000 && ((uintptr_t)gb_mem & 0xffff) == 0);
    static uint16_t prog[32];
    for (uint i = 0; i < gb_addr_program.length; i++) prog[i] = gb_addr_program.instructions[i];
    prog[gb_addr_offset_kset] = (uint16_t)pio_encode_set(pio_y, base & 7);
    pio_program_t pp = gb_addr_program;
    pp.instructions = prog;
    uint off_addr = pio_add_program(pa, &pp);
    uint off_wr = pio_add_program(pa, &gb_wr_program);
    uint off_data = pio_add_program(pd, &gb_data_program);
    uint off_oe = pio_add_program(pd, &gb_oe_program);
    for (uint p = PIN_D0; p < PIN_D0 + 8; p++) pio_gpio_init(pd, p);
    pio_sm_claim(pa, SM_ADDR); pio_sm_claim(pa, SM_WR); pio_sm_claim(pd, SM_DATA); pio_sm_claim(pd, SM_OE);

    int dma_a = dma_claim_unused_channel(true);
    dma_b = dma_claim_unused_channel(true);
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    pio_sm_config c = gb_addr_program_get_default_config(off_addr);
    sm_config_set_in_pins(&c, 0);
    sm_config_set_jmp_pin(&c, 14);
    sm_config_set_in_shift(&c, false, false, 32);
    sm_config_set_mov_status(&c, STATUS_RX_LESSTHAN, 1);
    pio_sm_init(pa, SM_ADDR, off_addr, &c);
    pio_sm_put(pa, SM_ADDR, (uint32_t)(gb_mem + 0x4000) >> 14);
    pio_sm_exec(pa, SM_ADDR, pio_encode_pull(false, true));
    pio_sm_exec(pa, SM_ADDR, pio_encode_mov(pio_x, pio_osr));
    pio_sm_exec(pa, SM_ADDR, pio_encode_jmp(off_addr));

    c = gb_wr_program_get_default_config(off_wr);
    sm_config_set_in_pins(&c, 0);
    sm_config_set_jmp_pin(&c, PIN_WR);
    sm_config_set_out_shift(&c, true, false, 32);
    sm_config_set_in_shift(&c, false, false, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(pa, SM_WR, off_wr, &c);

    c = gb_data_program_get_default_config(off_data);
    sm_config_set_out_pins(&c, PIN_D0, 8);
    sm_config_set_out_shift(&c, true, false, 32);
    pio_sm_init(pd, SM_DATA, off_data, &c);

    c = gb_oe_program_get_default_config(off_oe);
    sm_config_set_in_pins(&c, 13);
    sm_config_set_in_pin_count(&c, 14);
    sm_config_set_out_pins(&c, PIN_D0, 8);
    sm_config_set_out_shift(&c, true, false, 32);
    pio_sm_init(pd, SM_OE, off_oe, &c);

    dma_channel_config ca = dma_channel_get_default_config(dma_a);    // RX FIFO -> B's read address
    channel_config_set_transfer_data_size(&ca, DMA_SIZE_32);
    channel_config_set_read_increment(&ca, false);
    channel_config_set_write_increment(&ca, false);
    channel_config_set_dreq(&ca, pio_get_dreq(pa, SM_ADDR, false));
    channel_config_set_chain_to(&ca, dma_b);
    channel_config_set_high_priority(&ca, true);
    dma_channel_configure(dma_a, &ca, &dma_hw->ch[dma_b].read_addr, &pa->rxf[SM_ADDR], 1, false);

    dma_channel_config cb = dma_channel_get_default_config(dma_b);    // the byte -> gb_data TX FIFO
    channel_config_set_transfer_data_size(&cb, DMA_SIZE_8);
    channel_config_set_read_increment(&cb, false);
    channel_config_set_write_increment(&cb, false);
    channel_config_set_dreq(&cb, DREQ_FORCE);
    channel_config_set_chain_to(&cb, dma_a);
    channel_config_set_high_priority(&cb, true);
    dma_channel_configure(dma_b, &cb, &pd->txf[SM_DATA], gb_mem, 1, false);

    pio_sm_set_enabled(pd, SM_DATA, true);
    pio_sm_set_enabled(pd, SM_OE, true);
    dma_channel_start(dma_a);
    pio_sm_set_enabled(pa, SM_ADDR, true);
    pio_sm_set_enabled(pa, SM_WR, true);
}

// ---------------------------------------------------------------- cart power

static volatile bool cart_power, want_reset;
static volatile uint32_t vcc_mv, starts;

// Boot logo: the boot ROM reads the header logo (0104-0133) twice, first to draw it, then ~2 s later to check
// it against its own copy (a mismatch locks the console). The custom logo is served for the first read, and the
// real one (from the display ROM) is back in place well before the check (LOGO_MS after the start).
// The Analogue Pocket instead checks the logo itself, ~31 ms after power-on: it reads 7F08, 7F09, 7F03, 7FFF,
// then 0104-0133 (~11 us a byte), and from ~55 ms the whole ROM. A Game Boy's boot ROM reads nothing outside the
// header (0104-014F) before its own check. So until LOGO_MS the main loop watches the address bus (the bus
// DMA's read pointer follows it continuously), and any ROM address past the header means the Pocket (or another
// reader): the real logo goes back at once (the first 7Fxx read comes ~28 us before the logo).
#define LOGO_ADDR 0x104
#define LOGO_MS   700
enum { LOGO_IDLE, LOGO_WATCH };
static volatile int logo_state;
static uint32_t logo_t0, logo_shown, logo_withdrawn, logo_wd_addr, logo_wd_us;
#define TRACE_N 400
static uint16_t trace_off[TRACE_N];          // address-bus changes (ROM area) after the last start (console t)
static uint32_t trace_us[TRACE_N], trace_n;

static void cart_start(void) {               // from the pace interrupt
    memcpy(gb_mem + LOGO_ADDR, boot_logo, sizeof boot_logo);
    logo_t0 = time_us_32();
    logo_state = LOGO_WATCH;
    gb_mem[READY_ADDR] = 0;
    want_reset = true;                       // the game starts over with the Game Boy
    gpio_put(PIN_OE, 1);
    busy_wait_us_32(5);
    gpio_put(PIN_RSTHOLD, 0);
    cart_power = true;
    starts++;
}

static void cart_stop(void) {
    gpio_put(PIN_RSTHOLD, 1);
    gpio_put(PIN_OE, 0);
    cart_power = false;
}

// ---------------------------------------------------------------- audio + power (core 0, PWM wrap interrupt)

#define RING_N 4096
#define RING_TARGET (2 * 548)                // ~2 frames queued
static int16_t ring[RING_N];                 // mono
static volatile uint32_t ring_r, ring_w;     // free-running
static volatile uint32_t underruns;
static int gain16 = 16;                      // 16 = 1x
static uint vin_slice, pace_top;

static void __not_in_flash_func(pace_irq)(void) {
    pwm_hw->intr = 1u << PACE_SLICE;
    static uint32_t rng = 1, tick, off_count;
    static int err;                          // noise-shaping error, 1/256 LSB
    int m = 0;
    uint32_t r = ring_r;
    if (r != ring_w) {
        m = ring[r & (RING_N - 1)] * gain16 >> 4;
        ring_r = r + 1;
    } else if (cart_power) {
        underruns++;
    }
    rng = rng * 1664525u + 1013904223u;
    int dither = (int)((rng >> 24) & 0xff) - (int)((rng >> 16) & 0xff);   // TPDF, +-1 LSB
    int y = 128 * 256 + m * 126 / 128 + err + dither;   // m full scale (+-32768) = +-126 LSB
    int v = (y + 128) >> 8;
    if (v < 0) v = 0; else if (v > 255) v = 255;
    err = y - v * 256;
    if (err > 256) err = 256; else if (err < -256) err = -256;
    pwm_hw->slice[vin_slice].cc = (uint32_t)v;

    if (++tick >= AUDIO_SAMPLE_RATE / 1000) {   // ~1 kHz: cart VCC
        tick = 0;
        uint32_t mv = (adc_hw->result & 0xfff) * 6600u / 4095u;
        vcc_mv = mv;
        if (!cart_power) {
            if (mv > VCC_ON_MV) cart_start();
        } else {
            off_count = mv < VCC_OFF_MV ? off_count + 1 : 0;
            if (off_count >= VCC_OFF_MS) {
                off_count = 0;
                cart_stop();
            }
        }
        static uint32_t led;
        if (++led >= (cart_power ? 100u : 500u)) { led = 0; gpio_xor_mask64(1ull << PIN_LED); }
    }
}

// The emulator makes 548 samples per real Game Boy frame (59.73 Hz): ~32730 a second. The pace rate starts
// there and is trimmed by the ring level, so playback follows the Game Boy's clock.
static void pace_trim(void) {
    int fill = (int)(ring_w - ring_r);
    int adj = (fill - RING_TARGET) / 64;     // fuller: play faster
    if (adj > 20) adj = 20; else if (adj < -20) adj = -20;
    pwm_hw->slice[PACE_SLICE].top = (uint32_t)((int)pace_top - adj);
}

static void audio_init(void) {
    gpio_set_function(PIN_VINPWM, GPIO_FUNC_PWM);
    vin_slice = pwm_gpio_to_slice_num(PIN_VINPWM);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_wrap(&c, 255);
    pwm_init(vin_slice, &c, true);
    pwm_set_gpio_level(PIN_VINPWM, 128);

    pace_top = (uint)((clock_get_hz(clk_sys) * 70224ull + 548ull * 4194304ull / 2) / (548ull * 4194304ull)) - 1;
    pwm_config pc = pwm_get_default_config();
    pwm_config_set_wrap(&pc, (uint16_t)pace_top);
    pwm_init(PACE_SLICE, &pc, true);
    irq_set_exclusive_handler(PWM_IRQ_WRAP_0, pace_irq);
    irq_set_priority(PWM_IRQ_WRAP_0, 0x40);
    pwm_hw->intr = 1u << PACE_SLICE;
    pwm_set_irq_enabled(PACE_SLICE, true);
    irq_set_enabled(PWM_IRQ_WRAP_0, true);
}

// ---------------------------------------------------------------- the emulator

static struct gb_s gb;
static uint8_t cart_ram[0x8000];             // up to 32 KB; not saved across power cycles yet
static char rom_title[17];
static uint32_t frames, emu_us_max, emu_us_sum, emu_errors;

// Registers mirrored per line, in the order they are written (LCDC last: it may turn the LCD on)
#define NREG 8
static const uint8_t REG_IO[NREG] = {0x42, 0x43, 0x4a, 0x4b, 0x47, 0x48, 0x49, 0x40};   // SCY SCX WY WX BGP OBP0 OBP1 LCDC
#define R_LCDC 7
static uint8_t line_regs[LCD_HEIGHT][NREG];
static uint8_t line_seen[LCD_HEIGHT];
static uint32_t lines_this_frame;

static uint8_t __not_in_flash_func(rom_read)(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return addr < game_rom_size ? game_rom[addr] : 0xff;
}

static uint8_t cram_read(struct gb_s *g, const uint_fast32_t addr) {
    (void)g;
    return cart_ram[addr & (sizeof cart_ram - 1)];
}

static void cram_write(struct gb_s *g, const uint_fast32_t addr, const uint8_t val) {
    (void)g;
    cart_ram[addr & (sizeof cart_ram - 1)] = val;
}

static void emu_error(struct gb_s *g, const enum gb_error_e e, const uint16_t addr) {
    (void)g;
    if (emu_errors++ < 10) printf("emulator error %d at %04x: resetting\n", (int)e, addr);
    want_reset = true;
}

static void __not_in_flash_func(lcd_line)(struct gb_s *g, const uint8_t *pixels, const uint_fast8_t line) {
    (void)pixels;
    for (int i = 0; i < NREG; i++) line_regs[line][i] = g->hram_io[REG_IO[i]];
    line_seen[line] = 1;
    lines_this_frame++;
}

static bool emu_init(void) {
    enum gb_init_error_e e = gb_init(&gb, rom_read, cram_read, cram_write, emu_error, NULL);
    if (e != GB_INIT_NO_ERROR) {
        printf("game ROM not supported (gb_init error %d)\n", (int)e);
        return false;
    }
    gb_init_lcd(&gb, lcd_line);
    minigb_apu_audio_init(&apu);
    gb_get_rom_name(&gb, rom_title);
    return true;
}

static void emu_frame(void) {
    static int16_t buf[2 * 600];              // AUDIO_SAMPLES_TOTAL (548 x 2) is not a constant expression
    uint32_t t0 = time_us_32();
    memset(line_seen, 0, sizeof line_seen);
    lines_this_frame = 0;
    gb_run_frame(&gb);
    minigb_apu_audio_callback(&apu, buf);
    uint32_t dt = time_us_32() - t0;
    if (dt > emu_us_max) emu_us_max = dt;
    emu_us_sum += dt;
    uint32_t w = ring_w;
    for (uint i = 0; i < AUDIO_SAMPLES; i++) ring[w++ & (RING_N - 1)] = (int16_t)((buf[2 * i] + buf[2 * i + 1]) >> 1);
    ring_w = w;
    frames++;
}

// ---------------------------------------------------------------- frame programs for the real Game Boy

#define VRAM_BUDGET    650                   // M-cycles of VRAM writes per VBlank (~1140 in all)
#define BULK_WORDS     300                   // changed VRAM words above which a full copy (LCD off) is used
#define HANDLER_MAX    96                    // bytes of one line handler, at most

static uint8_t real_vram[0x2000];            // what the real Game Boy's VRAM holds once its programs ran
static bool full_sync;                       // real VRAM unknown: next program copies everything
static uint32_t gen_us, last_diff, last_written, last_events, max_events, bulks, carried;

static uint8_t *ep, *ebuf;                   // emitter
static uint32_t ebase;
static inline void e1(uint8_t a) { *ep++ = a; }
static inline void e2(uint8_t a, uint8_t b) { ep[0] = a; ep[1] = b; ep += 2; }
static inline void e3(uint8_t a, uint16_t w) { ep[0] = a; ep[1] = (uint8_t)w; ep[2] = (uint8_t)(w >> 8); ep += 3; }
static inline uint16_t eaddr(void) { return (uint16_t)(ebase + (uint32_t)(ep - ebuf)); }

static void make_program(uint8_t n) {
    uint32_t t0 = time_us_32();
    ebuf = gb_mem + PROG_ADDR(n);
    ebase = PROG_ADDR(n);
    ep = ebuf + 6;
    uint16_t full = eaddr();
    bool lcd_on = lines_this_frame != 0;

    // lines the emulator didn't draw (LCD switched on mid-frame): the nearest drawn line's registers
    if (lcd_on) {
        int first = 0;
        while (!line_seen[first]) first++;
        for (int l = 0; l < first; l++) memcpy(line_regs[l], line_regs[first], NREG);
        for (int l = first + 1; l < LCD_HEIGHT; l++) if (!line_seen[l]) memcpy(line_regs[l], line_regs[l - 1], NREG);
    }

    uint32_t diff = 0;
    const uint32_t *ev = (const uint32_t *)gb.vram, *rv = (const uint32_t *)real_vram;
    for (int i = 0; i < 0x2000 / 4; i++) if (ev[i] != rv[i]) diff++;   // in words: enough to choose
    last_diff = diff;

    // VRAM
    if (full_sync || diff > BULK_WORDS || (!lcd_on && diff)) {
        memcpy(gb_mem + SNAP_ADDR, gb.vram, 0x2000);
        memcpy(real_vram, gb.vram, 0x2000);
        e3(0xcd, BULK_ADDR);                 // call Bulk: LCD off, copy all
        full_sync = false;
        bulks++;
        last_written = 0x2000;
    } else {
        uint32_t cyc = 0, written = 0;
        int hl = -1, a = -1;
        for (int addr = 0; addr < 0x2000; addr++) {
            uint8_t v = gb.vram[addr];
            if (v == real_vram[addr]) continue;
            uint32_t cost = 2 + (hl == addr ? 0 : 3) + (a == v ? 0 : 2);
            if (cyc + cost > VRAM_BUDGET) { carried++; break; }
            if (hl != addr) e3(0x21, (uint16_t)(0x8000 + addr));   // ld hl, nn
            if (a != v) e2(0x3e, v);                                // ld a, n
            e1(0x22);                                               // ld [hl+], a
            hl = addr + 1;
            a = v;
            real_vram[addr] = v;
            cyc += cost;
            written++;
        }
        last_written = written;
    }

    // OAM
    memcpy(gb_mem + CART_OAM_ADDR, gb.oam, 0xa0);
    e2(0x3e, CART_OAM_ADDR >> 8);                 // ld a, page
    e3(0xcd, DMARUN_ADDR);                   // call DmaRun

    // restart: line 0 registers, then the first line handler
    uint16_t restart = eaddr();
    uint8_t r0[NREG];
    if (lcd_on) {
        memcpy(r0, line_regs[0], NREG);
        r0[R_LCDC] |= 0x80;
    } else {
        for (int i = 0; i < NREG; i++) r0[i] = gb.hram_io[REG_IO[i]];
        r0[R_LCDC] = 0x80;                   // LCD on, nothing shown: the game has its LCD off
    }
    for (int i = 0; i < NREG; i++) { e2(0x3e, r0[i]); e2(0xe0, REG_IO[i]); }
    uint8_t *patch = NULL;                   // where the next handler's line and address go
    e2(0x3e, 0xff);                          // ld a, LYC (patched)
    e2(0xe0, 0x45);
    patch = ep - 3;
    e2(0x3e, 0); e2(0xe0, HEVT_LO);          // ld a, lo / ldh [hEvtLo], a (patched)
    e2(0x3e, 0); e2(0xe0, HEVT_HI);
    uint8_t *patch_addr = ep - 7;
    e1(0xc9);                                // ret

    // line handlers: run in HBlank of line L - 1, so line L is drawn with its registers
    uint32_t events = 0;
    uint8_t *end = ebuf + PROG_SIZE;
    for (int l = 1; lcd_on && l < LCD_HEIGHT; l++) {
        if (!memcmp(line_regs[l], line_regs[l - 1], NREG)) continue;
        if (end - ep < HANDLER_MAX) break;   // out of room: the rest of the frame keeps these registers
        uint16_t h = eaddr();
        patch[0] = (uint8_t)(l - 1);         // previous: LYC = L - 1, hEvt = h
        patch_addr[0] = (uint8_t)h;
        patch_addr[4] = (uint8_t)(h >> 8);
        e2(0xf0, 0x41); e2(0xe6, 0x03); e2(0x20, 0xfa);   // wait for mode 0
        for (int i = 0; i < NREG; i++) {
            if (line_regs[l][i] == line_regs[l - 1][i]) continue;
            uint8_t v = line_regs[l][i];
            if (i == R_LCDC) v |= 0x80;      // the LCD can only be switched off in VBlank
            e2(0x3e, v); e2(0xe0, REG_IO[i]);
        }
        e2(0x3e, 0xff); e2(0xe0, 0x45);      // next LYC (patched by the next handler)
        patch = ep - 3;
        e2(0x3e, 0); e2(0xe0, HEVT_LO);
        e2(0x3e, 0); e2(0xe0, HEVT_HI);
        patch_addr = ep - 7;
        e1(0xe1); e1(0xf1); e1(0xd9);        // pop hl, pop af, reti
        events++;
    }
    last_events = events;
    if (events > max_events) max_events = events;

    ebuf[0] = 0xc3; ebuf[1] = (uint8_t)full; ebuf[2] = (uint8_t)(full >> 8);         // jp full
    ebuf[3] = 0xc3; ebuf[4] = (uint8_t)restart; ebuf[5] = (uint8_t)(restart >> 8);   // jp restart
    __dmb();
    gb_mem[READY_ADDR] = n;
    gen_us = time_us_32() - t0;
}

// ---------------------------------------------------------------- diagnostics, console

#define DIAG_MAGIC 0xd1a90004u
static uint32_t diag_kind, diag_pc, diag_lr;
static volatile uint8_t buttons;
static uint32_t writes, acks;

void __attribute__((used)) hardfault_c(uint32_t *frame) {
    watchdog_hw->scratch[4] = DIAG_MAGIC;
    watchdog_hw->scratch[6] = frame[6];
    watchdog_hw->scratch[7] = frame[5];
    watchdog_reboot(0, 0, 0);
    while (true) tight_loop_contents();
}

void __attribute__((naked)) isr_hardfault(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b hardfault_c\n");
}

static void diag_print(void) {
    if (diag_kind == 2) printf("LAST CRASH: hard fault at pc %08lx lr %08lx\n", (unsigned long)diag_pc,
                               (unsigned long)diag_lr);
    else if (diag_kind == 1) printf("LAST CRASH: watchdog (main loop stuck > 3 s)\n");
}

static void status(void) {
    diag_print();
    printf("game \"%s\" (%lu KB), %lu frames, emulation %lu us/frame avg, %lu max, program %lu us, errors %lu\n",
           rom_title, (unsigned long)(game_rom_size / 1024), (unsigned long)frames,
           (unsigned long)(frames ? emu_us_sum / frames : 0), (unsigned long)emu_us_max, (unsigned long)gen_us,
           (unsigned long)emu_errors);
    printf("display: last frame %lu VRAM words changed, %lu bytes written, %lu line handlers (max %lu), "
           "%lu full copies, %lu frames over the VRAM budget\n", (unsigned long)last_diff,
           (unsigned long)last_written, (unsigned long)last_events, (unsigned long)max_events,
           (unsigned long)bulks, (unsigned long)carried);
    printf("cart VCC %lu mV, Game Boy %s (%lu starts), buttons %02x, %lu writes, %lu frame acks, "
           "audio ring %ld, underruns %lu, volume %d/16\n", (unsigned long)vcc_mv, cart_power ? "running" : "off",
           (unsigned long)starts, buttons, (unsigned long)writes, (unsigned long)acks,
           (long)(ring_w - ring_r), (unsigned long)underruns, gain16);
    printf("boot logo: shown %lu times, withdrawn for another reader (Pocket) %lu times (last: at %04lx, %lu us after "
           "the start)\n", (unsigned long)logo_shown, (unsigned long)logo_withdrawn, (unsigned long)logo_wd_addr,
           (unsigned long)logo_wd_us);
    emu_us_max = 0;
}

static void help(void) {
    printf("mGB cart emulator: s status, +/- volume, r reset the game, R reset the Game Boy, t bus trace after the last start, l last crash, "
           "h help\n");
}

// ---------------------------------------------------------------- main

static void pins_init(void) {
    for (uint p = 0; p <= PIN_RST; p++) {    // bus: inputs, no pulls
        gpio_init(p);
        gpio_disable_pulls(p);
    }
    for (uint p = PIN_D0; p < PIN_D0 + 8; p++) {
        gpio_set_slew_rate(p, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(p, GPIO_DRIVE_STRENGTH_8MA);
    }
    gpio_init(PIN_OE);                       // OE low first, then reset hold
    gpio_put(PIN_OE, 0);
    gpio_set_dir(PIN_OE, GPIO_OUT);
    gpio_init(PIN_RSTHOLD);
    gpio_put(PIN_RSTHOLD, 1);
    gpio_set_dir(PIN_RSTHOLD, GPIO_OUT);
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);
}

// Right after a start, until LOGO_MS: watch the address bus for a reader other than a boot ROM (see cart_start)
static void __not_in_flash_func(logo_watch)(void) {
    logo_shown++;
    trace_n = 0;
    uint32_t prev = 0xffffffff;
    while (logo_state == LOGO_WATCH) {
        uint32_t now = time_us_32();
        if (now - logo_t0 >= LOGO_MS * 1000u) break;
        uint32_t off = dma_hw->ch[dma_b].read_addr - (uintptr_t)gb_mem;
        if (off == prev) continue;
        if (off < 0x8000 && trace_n < TRACE_N) { trace_off[trace_n] = (uint16_t)off; trace_us[trace_n++] = now - logo_t0; }
        if (off >= 0x150 && off < 0x8000) {   // ROM past the header: not a boot ROM
            memcpy(gb_mem + LOGO_ADDR, display_rom + LOGO_ADDR, sizeof boot_logo);
            logo_shown--;
            logo_withdrawn++;
            logo_wd_addr = off;
            logo_wd_us = now - logo_t0;
            break;
        }
        prev = off;
    }
    memcpy(gb_mem + LOGO_ADDR, display_rom + LOGO_ADDR, sizeof boot_logo);   // the real logo for the check
    logo_state = LOGO_IDLE;
}

int main(void) {
    pins_init();
    if (watchdog_caused_reboot() || watchdog_hw->scratch[4] == DIAG_MAGIC) {
        diag_kind = watchdog_hw->scratch[4] == DIAG_MAGIC ? 2 : 1;
        diag_pc = watchdog_hw->scratch[6];
        diag_lr = watchdog_hw->scratch[7];
    }
    watchdog_hw->scratch[4] = 0;
    vreg_set_voltage(VREG_VOLTAGE_1_15);
    sleep_ms(2);
    set_sys_clock_khz(200000, true);
    stdio_init_all();

    memset(gb_mem, 0, sizeof gb_mem);
    memcpy(gb_mem, display_rom, 0x1000);
    bool ok = emu_init();
    bus_start();

    adc_init();                              // free-running on the VCC sense input
    adc_gpio_init(PIN_VSENSE);
    adc_select_input(PIN_VSENSE - 40);
    adc_run(true);
    audio_init();

    watchdog_enable(3000, true);
    PIO pa = BUS_PIO_ADDR;
    bool was_connected = false;
    uint32_t banner_at = 0;
    while (true) {
        watchdog_update();
        if (logo_state == LOGO_WATCH) logo_watch();   // blocks until LOGO_MS after the start
        if (want_reset) {
            want_reset = false;
            gb_reset(&gb);
            minigb_apu_audio_init(&apu);
            ring_w = ring_r;
            full_sync = true;
        }
        int ack = -1;
        while (!(pa->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WR)))) {   // Game Boy writes
            uint32_t w = pa->rxf[SM_WR];
            writes++;
            if ((w & 0xf000) == 0x2000) buttons = (uint8_t)(w >> 16);
            else if ((w & 0xf000) == 0x3000) ack = (int)((w >> 16) & 0xff);
        }
        if (ack >= 0 && (uint8_t)(ack + 1) == gb_mem[READY_ADDR]) ack = -1;   // repeated: n + 1 is ready
        if (ack >= 0 && ok && cart_power && !want_reset) {   // program n ran: emulate and prepare n + 1
            acks++;
            gb.direct.joypad = (uint8_t)~buttons;   // active low, same bit order
            emu_frame();
            make_program((uint8_t)(ack + 1));
            pace_trim();
        }

        bool conn = stdio_usb_connected();
        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (conn && !was_connected) banner_at = now + 50;   // let the terminal settle (no sleep: audio)
        if (banner_at && (int32_t)(now - banner_at) >= 0) {
            banner_at = 0;
            status();
            help();
            if (!ok) printf("game ROM not supported: nothing to run\n");
        }
        was_connected = conn;
        int c = getchar_timeout_us(0);
        switch (c) {
        case 's': status(); break;
        case '+': if (gain16 < 64) gain16 += 2; printf("volume %d/16\n", gain16); break;
        case '-': if (gain16 > 2) gain16 -= 2; printf("volume %d/16\n", gain16); break;
        case 'r': want_reset = true; printf("game reset\n"); break;
        case 'R':
            if (cart_power) { cart_stop(); sleep_ms(200); cart_start(); printf("Game Boy reset\n"); }
            break;
        case 'l': diag_print(); break;
        case 't':
            printf("address bus after the last start (ROM area, address@us), %lu changes:\n", (unsigned long)trace_n);
            for (uint32_t i = 0; i < trace_n; i++)
                printf("%04x@%lu%s", trace_off[i], (unsigned long)trace_us[i], i % 8 == 7 ? "\n" : "  ");
            printf("\n");
            break;
        case 'h': case '?': help(); break;
        default: break;
        }
    }
}
