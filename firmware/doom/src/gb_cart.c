// mGB cart side of the Game Boy Doom port.
//
// Bus: the bring-up firmware's PIO + DMA read engine (FW-B2) serves the Doom display ROM (gbrom/doom_gb.asm) and
// the frame buffers from RAM; a fourth state machine captures writes, so neither core watches the bus (Doom needs
// both). Writes: 2xxx = buttons, 3xxx = "frame n into buffer n & 1" (31xx: a DMG frame, 160x72 grayscale, at
// 4000 / 6000). The request is served on core 1 by the PIO interrupt, then 3FF0 = n tells the Game Boy it is
// ready. CGB frames are hi-color (tiles, attributes and per-line palettes, at 1000 / 4000): the Game Boy reads
// the shown frame's palettes during display, so the next frame is rendered ahead into private RAM and only
// copied into a cart buffer when requested (by then that buffer is no longer on screen).
//
// Audio: Doom's mixer output is played on the VIN pin (GPIO34, 8-bit PWM at ~1 MHz) at 49716 Hz, paced by the
// wrap interrupt of an unused PWM slice, with TPDF dither and first-order noise shaping (as the USB audio path).
// The same interrupt watches cart VCC (1 kHz) and starts / stops the Game Boy (FW-B6, FW-R5 order).

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/audio.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/stdio_usb.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/qmi.h"
#include "gbbus.pio.h"
#include "gb_cart.h"

#define PIN_A0      0
#define PIN_D0      16
#define PIN_WR      24
#define PIN_RD      25
#define PIN_CS      26
#define PIN_RST     28   // /RST sense
#define PIN_OE      29   // TXS0108E OE, 5.1k pull-down
#define PIN_RSTHOLD 30   // BSS138 gate: high = Game Boy held in reset
#define PIN_VINPWM  34
#define PIN_LED     39
#define PIN_VSENSE  44   // ADC4, cart VCC / 2

#define VCC_ON_MV  4400
#define VCC_OFF_MV 4200
#define VCC_OFF_MS 10

#define AUDIO_RATE 49716
#define PACE_SLICE 11    // GPIO38/39: 39 is the LED (SIO), so this slice drives nothing

const uint8_t gb_gamma[256] = {
    0, 9, 14, 18, 21, 24, 27, 29, 32, 34, 37, 39, 41, 43, 45, 47,
    48, 50, 52, 54, 55, 57, 59, 60, 62, 63, 65, 66, 68, 69, 71, 72,
    73, 75, 76, 77, 79, 80, 81, 83, 84, 85, 86, 88, 89, 90, 91, 92,
    94, 95, 96, 97, 98, 99, 100, 102, 103, 104, 105, 106, 107, 108, 109, 110,
    111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126,
    127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 137, 138, 139, 140, 141,
    142, 143, 144, 145, 145, 146, 147, 148, 149, 150, 151, 151, 152, 153, 154, 155,
    156, 156, 157, 158, 159, 160, 161, 161, 162, 163, 164, 165, 165, 166, 167, 168,
    169, 169, 170, 171, 172, 173, 173, 174, 175, 176, 176, 177, 178, 179, 179, 180,
    181, 182, 182, 183, 184, 185, 185, 186, 187, 188, 188, 189, 190, 191, 191, 192,
    193, 194, 194, 195, 196, 196, 197, 198, 199, 199, 200, 201, 201, 202, 203, 203,
    204, 205, 206, 206, 207, 208, 208, 209, 210, 210, 211, 212, 212, 213, 214, 214,
    215, 216, 216, 217, 218, 218, 219, 220, 220, 221, 222, 222, 223, 224, 224, 225,
    226, 226, 227, 228, 228, 229, 230, 230, 231, 231, 232, 233, 233, 234, 235, 235,
    236, 237, 237, 238, 238, 239, 240, 240, 241, 242, 242, 243, 243, 244, 245, 245,
    246, 247, 247, 248, 248, 249, 250, 250, 251, 251, 252, 253, 253, 254, 254, 255
};

// ROM bank 0 at 0000-3FFF and the frame buffers at 4000-7FFF. gb_addr forms (0x2000 | k) << 16 | A15..A0 for
// A14 = 0, so this must sit on a 64 KB boundary in the first 512 KB of RAM; only 0000-3FFF is read through it
// (the Game Boy never reads 8000-BFFF from the cart here). A14 = 1 reads X << 14 | A13..A0 = the frame buffers.
static uint8_t gb_mem[0x8000] __attribute__((aligned(0x10000)));
#define READY_ADDR 0x3ff0
extern const uint8_t gb_rom[0x4000];         // gbrom.S

#define BUS_PIO_ADDR pio1
#define BUS_PIO_DATA pio0
static const uint SM_ADDR = 0, SM_WR = 1, SM_DATA = 0, SM_OE = 1;
static int dma_a = -1, dma_b = -1;

static volatile uint8_t buttons;
static volatile uint8_t gb_diag[4];
static volatile uint8_t hdma_hist[8], hdma_i;       // HDMA5 at the last 8 VBlanks
static volatile uint32_t vbl_over, vbl_over_max;   // VBlanks whose work ran into the screen, the furthest line
extern volatile uint32_t gb_doom_fresh, gb_doom_stale, gb_fit_us;   // gb_video.c          // written by the ROM to 38xx: 0 KEY1 after the speed switch, 1 late lines
static volatile bool cart_power, flash_busy, render_active;
static volatile uint32_t frames, requests, writes, vcc_mv, starts, underruns, render_us;
static int gain16 = 32;                      // audio gain, 16 = 1x

// ---------------------------------------------------------------- diagnostics
// Watchdog scratch registers survive the reboot: [4] magic, [5] stage, [6] fault PC, [7] fault LR.
#define DIAG_MAGIC 0xd1a90002u
static const char *const STAGES[] = {"?", "early init", "clock set", "cart engine up", "Doom init",
                                     "graphics up", "game loop"};
static uint32_t diag_kind, diag_stage, diag_pc, diag_lr, boot_ms[8];

void gb_stage(uint32_t n) {
    watchdog_hw->scratch[5] = n;
    if (n < 8 && !boot_ms[n]) boot_ms[n] = to_ms_since_boot(get_absolute_time()) | 1u;
}

void __attribute__((used)) gb_hardfault_c(uint32_t *frame) {
    watchdog_hw->scratch[4] = DIAG_MAGIC;
    watchdog_hw->scratch[6] = frame[6];      // stacked PC
    watchdog_hw->scratch[7] = frame[5];      // stacked LR
    watchdog_reboot(0, 0, 0);
    while (true) tight_loop_contents();
}

void __attribute__((naked)) isr_hardfault(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b gb_hardfault_c\n");
}

static void diag_boot(void) {
    if (watchdog_caused_reboot() || watchdog_hw->scratch[4] == DIAG_MAGIC) {
        diag_kind = watchdog_hw->scratch[4] == DIAG_MAGIC ? 2 : 1;   // 2 = fault, 1 = hang
        diag_stage = watchdog_hw->scratch[5];
        diag_pc = watchdog_hw->scratch[6];
        diag_lr = watchdog_hw->scratch[7];
    }
    watchdog_hw->scratch[4] = 0;
    watchdog_hw->scratch[6] = 0;
}

static void diag_print(void) {
    uint32_t st = diag_stage < sizeof STAGES / sizeof STAGES[0] ? diag_stage : 0;
    if (diag_kind == 2) printf("LAST REBOOT: hard fault at pc %08lx lr %08lx (stage: %s)\n",
                               (unsigned long)diag_pc, (unsigned long)diag_lr, STAGES[st]);
    else if (diag_kind == 1) printf("LAST REBOOT: watchdog, stuck > 10 s in stage: %s\n", STAGES[st]);
    printf("boot:");
    for (int i = 1; i < (int)(sizeof STAGES / sizeof STAGES[0]); i++)
        if (boot_ms[i]) printf("  %s %lu ms", STAGES[i], (unsigned long)(boot_ms[i] & ~1u));
    printf("\n");
}

void gb_cart_poll(void);

// Called from Doom's sound update, which runs on both cores (core 1 updates the sound while it waits for its
// part of the rendering). Only core 0 counts: the USB console (TinyUSB) must not be used from both cores (doing
// so wedged USB, and then the game: core 1 blocked in stdio, core 0 waiting for core 1), and the watchdog
// should see core 0's game loop.
void gb_watchdog(void) {
    if (get_core_num() != 0) return;
    watchdog_update();
    static uint32_t last;
    uint32_t now = time_us_32();
    if (now - last > 20000) {                // console every 20 ms, from wherever Doom is waiting
        last = now;
        gb_cart_poll();
    }
}

// ---------------------------------------------------------------- pins, bus

void gb_cart_early_init(void) {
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

    diag_boot();
    gb_stage(1);
    stdio_init_all();                        // USB console first, so a hang later still leaves a port to reflash
    // Stay here a moment with only USB running: even a crash loop later leaves the port up long enough for a
    // 1200 baud touch (BOOTSEL). Longer after a crash, so the console can show what happened.
    uint32_t t0 = to_ms_since_boot(get_absolute_time()), wait = diag_kind ? 5000 : 2000;
    bool shown = false;
    while (to_ms_since_boot(get_absolute_time()) - t0 < wait) {
        if (diag_kind && !shown && stdio_usb_connected()) {
            sleep_ms(100);
            diag_print();
            shown = true;
        }
        tight_loop_contents();
    }
    watchdog_enable(10000, true);            // fed by the game loop and the sound update
}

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

    dma_channel_claim(11);                   // Doom streams the status bar from flash on channel 11
    dma_a = dma_claim_unused_channel(true);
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
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);   // 8 deep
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

// ---------------------------------------------------------------- writes: buttons and frame requests (core 1)

#define WR_IRQ_SOURCE (PIO_INTR_SM0_RXNEMPTY_BITS << SM_WR)

// Two interrupts on core 1: wr_irq (high priority, short) empties the write FIFO as soon as anything arrives:
// buttons, diagnostics, and frame requests into req_q; render_irq (lowest priority, pended by wr_irq) serves the
// requests, for ~20 ms each. (Serving them in wr_irq itself left the FIFO unread meanwhile: writes were lost,
// a lost request stalled the Game Boy.)
static volatile uint16_t req_q[16];          // frame number, | 0x100 for a DMG frame
static volatile uint32_t req_head, req_tail, req_lost;
static uint render_irq_num;

static void __not_in_flash_func(wr_irq)(void) {
    while (!(BUS_PIO_ADDR->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WR)))) {
        uint32_t w = BUS_PIO_ADDR->rxf[SM_WR];
        uint32_t a = w & 0xf000, d = (w >> 16) & 0xff;
        writes++;
        if ((w & 0xff00) == 0x3800) {
            if ((w & 0xff) < 4) gb_diag[w & 3] = (uint8_t)d;
            if ((w & 0xff) == 3) hdma_hist[hdma_i++ & 7] = (uint8_t)d;
            if ((w & 0xff) == 2) { if (d < 144) vbl_over++; if (d < 144 && d + 1u > vbl_over_max) vbl_over_max = d + 1; }
            continue;
        }
        if (a == 0x2000) buttons = (uint8_t)d;
        else if (a == 0x3000) {              // 31xx: DMG frame
            if (req_head - req_tail < 16) req_q[req_head++ & 15] = (uint16_t)(d | (w & 0x100));
            else req_lost++;
        }
    }
    if (req_head != req_tail) irq_set_pending(render_irq_num);
}

static void __not_in_flash_func(render_irq)(void) {
    render_active = true;
    __dmb();
    if (flash_busy) {                        // flash is being written: no flash code now (the next Game Boy
        render_active = false;               // write pends this again)
        return;
    }
    while (req_tail != req_head) {
        uint16_t q = req_q[req_tail & 15];
        req_tail++;
        int req = q & 0xff;
        bool dmg = q & 0x100;
        uint32_t t0 = time_us_32();
        if (dmg) {                           // DMG: render frame n straight into buffer n & 1
            gb_render_frame(gb_mem + 0x4000 + (req & 1) * 0x2000, 0, true);
            __dmb();
            gb_mem[READY_ADDR] = (uint8_t)req;
        } else {                             // CGB hi-color: publish the frame rendered ahead, then the next one
            static uint8_t ahead[GB_HC_BYTES];
            static bool have_ahead;
            static const uint16_t PAL_BUF[3] = {0x2900, 0x5900, 0x6700};   // line palettes: 3 buffers in turn
            static int pal_next;
            if (!have_ahead) gb_render_frame(ahead, 0, false);
            uint8_t *dst = gb_mem + ((req & 1) ? GB_HC_BUF1 : GB_HC_BUF0);
            memcpy(dst, ahead, GB_HC_PAL);   // tiles + attributes
            uint8_t bank = (uint8_t)((req & 1) << 3);   // frame n -> VRAM bank n & 1
            for (int j = 0; j < 18 * 32; j++) dst[GB_HC_ATTR + j] |= bank;
            uint16_t pa = PAL_BUF[pal_next];
            pal_next = (pal_next + 1) % 3;
            memcpy(gb_mem + pa, ahead + GB_HC_PAL, GB_HC_PAL_BYTES);
            dst[GB_HC_PALPTR] = (uint8_t)pa;
            dst[GB_HC_PALPTR + 1] = (uint8_t)(pa >> 8);
            __dmb();
            dst[GB_HC_TAG] = (uint8_t)req;   // the frame is there
            gb_mem[READY_ADDR] = (uint8_t)req;
            gb_render_frame(ahead, 0, false);
            have_ahead = true;
        }
        render_us = time_us_32() - t0;
        requests++;
        frames++;
    }
    render_active = false;
}

void gb_cart_core1_init(void) {
    render_irq_num = (uint)user_irq_claim_unused(true);
    irq_set_exclusive_handler(render_irq_num, render_irq);
    irq_set_priority(render_irq_num, 0xc0);   // lowest: it runs for ~20 ms
    irq_set_enabled(render_irq_num, true);
    irq_set_exclusive_handler(PIO1_IRQ_0, wr_irq);
    irq_set_priority(PIO1_IRQ_0, 0x80);      // above it: the FIFO is always emptied promptly
    hw_set_bits(&BUS_PIO_ADDR->inte0, WR_IRQ_SOURCE);
    irq_set_enabled(PIO1_IRQ_0, true);
}

uint8_t gb_cart_buttons(void) {
    return cart_power ? buttons : 0;
}

static uint32_t flash_irq_state;

void __not_in_flash_func(gb_flash_begin)(void) {
    flash_busy = true;
    __dmb();
    while (render_active) tight_loop_contents();
    flash_irq_state = save_and_disable_interrupts();   // the audio interrupt runs flash code
}

void __not_in_flash_func(gb_flash_end)(void) {
    restore_interrupts(flash_irq_state);
    flash_busy = false;
    __dmb();
}

// ---------------------------------------------------------------- audio + power (core 0, PWM wrap interrupt)

static audio_buffer_pool_t *apool;
static audio_buffer_t *abuf;
static uint32_t apos;
static uint vin_slice;

static audio_buffer_t *pool_take(audio_connection_t *c, bool block) { return get_free_audio_buffer(c->producer_pool, block); }
static void pool_give(audio_connection_t *c, audio_buffer_t *b) { queue_full_audio_buffer(c->producer_pool, b); }
static audio_connection_t conn = {.producer_pool_take = pool_take, .producer_pool_give = pool_give};

void gb_audio_init(struct audio_buffer_pool *pool) {
    conn.producer_pool = pool;
    pool->connection = &conn;
    apool = pool;
}

static void cart_start(void) {
    gb_mem[READY_ADDR] = 0;
    buttons = 0;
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

static void __not_in_flash_func(pace_irq)(void) {
    pwm_hw->intr = 1u << PACE_SLICE;

    static uint32_t rng = 1, tick, off_count;
    static int err;                          // noise-shaping error, 1/256 LSB
    int m = 0;
    if (!abuf && apool) {
        abuf = get_full_audio_buffer(apool, false);
        apos = 0;
        if (!abuf) underruns++;
    }
    if (abuf) {
        const int16_t *s = (const int16_t *)abuf->buffer->bytes + 2 * apos;
        m = (s[0] + s[1]) * gain16 >> 5;     // mono, then the gain (16 = 1x)
        if (++apos >= abuf->sample_count) {
            queue_free_audio_buffer(apool, abuf);
            abuf = NULL;
        }
    }
    rng = rng * 1664525u + 1013904223u;
    int dither = (int)((rng >> 24) & 0xff) - (int)((rng >> 16) & 0xff);   // TPDF, +-1 LSB
    int y = 128 * 256 + m * 126 / 128 + err + dither;   // in 1/256 LSB: m full scale (+-32768) = +-126 LSB
    int v = (y + 128) >> 8;
    if (v < 0) v = 0; else if (v > 255) v = 255;
    err = y - v * 256;
    if (err > 256) err = 256; else if (err < -256) err = -256;
    pwm_hw->slice[vin_slice].cc = (uint32_t)v;

    if (++tick >= AUDIO_RATE / 1000) {       // 1 kHz: cart VCC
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

// ---------------------------------------------------------------- init, console

void gb_cart_init(void) {
    memcpy(gb_mem, gb_rom, 0x4000);
    gb_palette_bytes(gb_mem + GB_PALETTE_ADDR);
    memset(gb_mem + 0x4000, 0, 0x4000);
    gb_mem[READY_ADDR] = 0;
    bus_start();

    adc_init();                              // free-running on the VCC sense input; read result directly
    adc_gpio_init(PIN_VSENSE);
    adc_select_input(PIN_VSENSE - 40);
    adc_run(true);

    gpio_set_function(PIN_VINPWM, GPIO_FUNC_PWM);
    vin_slice = pwm_gpio_to_slice_num(PIN_VINPWM);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_wrap(&c, 255);
    pwm_init(vin_slice, &c, true);
    pwm_set_gpio_level(PIN_VINPWM, 128);

    pwm_config pc = pwm_get_default_config();
    pwm_config_set_wrap(&pc, (uint16_t)(clock_get_hz(clk_sys) / AUDIO_RATE - 1));
    pwm_init(PACE_SLICE, &pc, true);
    irq_set_exclusive_handler(PWM_IRQ_WRAP_0, pace_irq);
    irq_set_priority(PWM_IRQ_WRAP_0, 0x40);
    pwm_hw->intr = 1u << PACE_SLICE;
    pwm_set_irq_enabled(PACE_SLICE, true);
    irq_set_enabled(PWM_IRQ_WRAP_0, true);
}

void gb_cart_poll(void) {
    int c = getchar_timeout_us(0);
    if (c < 0) return;
    switch (c) {
    case 's':
        diag_print();
        printf("cart VCC %lu mV, Game Boy %s (%lu starts), buttons %02x\n", (unsigned long)vcc_mv,
               cart_power ? "running" : "off", (unsigned long)starts, buttons);
        printf("frames %lu (last %lu us), cart writes %lu, ready %u, audio gain %d/16, underruns %lu\n",
               (unsigned long)frames, (unsigned long)render_us, (unsigned long)writes, gb_mem[READY_ADDR], gain16,
               (unsigned long)underruns);
        printf("frames taken from Doom: %lu new, %lu repeats (Doom not ready); colour fit %lu us of the last render\n",
               (unsigned long)gb_doom_fresh, (unsigned long)gb_doom_stale, (unsigned long)gb_fit_us);
        printf("Game Boy: KEY1 %02x (%s speed), last frame %u lines with late palette writes\n", gb_diag[0],
               gb_diag[0] & 0x80 ? "double" : "normal", gb_diag[1]);
        printf("HBlank DMA left at the last VBlanks (HDMA5, ff = done):");
        for (int j = 0; j < 8; j++) printf(" %02x", hdma_hist[(hdma_i + j) & 7]);
        printf("\n");
        printf("clk_sys %lu MHz, flash clkdiv %lu\n", (unsigned long)(clock_get_hz(clk_sys) / 1000000),
               (unsigned long)((qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB));
        printf("frame requests: %lu queued, %lu served, %lu lost (queue full)\n", (unsigned long)req_head,
               (unsigned long)req_tail, (unsigned long)req_lost);
        printf("VBlank work ended on line %u; %lu VBlanks ran into the screen (up to line %lu)\n", gb_diag[2],
               (unsigned long)vbl_over, (unsigned long)(vbl_over_max ? vbl_over_max - 1 : 0));
        break;
    case '+': if (gain16 < 128) gain16 += 4; printf("audio gain %d/16\n", gain16); break;
    case '-': if (gain16 > 4) gain16 -= 4; printf("audio gain %d/16\n", gain16); break;
    case 'l': diag_print(); break;
    case 'a': {                              // palettes + attribute map of the last frame
        uint8_t r = gb_mem[READY_ADDR];
        const uint8_t *fb = gb_mem + ((r & 1) ? GB_HC_BUF1 : GB_HC_BUF0);
        const uint8_t *lp = gb_mem + (fb[GB_HC_PALPTR] | fb[GB_HC_PALPTR + 1] << 8);
        printf("frame %u (hi-color), palettes 0-2 of lines 0, 60, 119 (CGB 15-bit):", r);
        for (int l = 0; l < 120; l += 60 - (l == 60)) {
            printf("\n  %3d:", l);
            for (int i = 0; i < GB_HC_PAL_LINE; i += 2) printf(" %04x", lp[l * GB_HC_PAL_LINE + i] | lp[l * GB_HC_PAL_LINE + i + 1] << 8);
        }
        const uint8_t *at = fb + GB_HC_ATTR;
        printf("\nattributes of frame %u:\n", r);
        for (int y = 0; y < 18; y++) {
            for (int x = 0; x < 20; x++) printf("%02x", at[y * 32 + x]);
            printf("\n");
        }
        break;
    }
    case 'r':
        if (cart_power) { cart_stop(); sleep_ms(200); cart_start(); printf("Game Boy reset\n"); }
        break;
    case 'h': case '?':
        printf("s status, l last reboot / boot stages, +/- audio gain, r reset the Game Boy\n");
        break;
    default: break;
    }
}
