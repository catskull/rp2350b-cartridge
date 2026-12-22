// mGB cart Game Gear emulator: a Game Gear game runs on the RP2350 (SMS Plus, from pico-smsplus), and the Game
// Boy is its screen, speaker and buttons.
//
// The Game Gear screen is 160x144, the Game Boy's size. Display: the Doom display ROM
// (firmware/doom/gbrom/doom_gb.asm) and its frame protocol, unchanged. On a CGB / Pocket in GBC mode: hi-color,
// every line with its own 3 palettes (hicolor.c), a new picture every 2 Game Boy frames (~30 fps); on a DMG
// 160x72 grayscale. (A Master System game shows the middle 160x144 of its 256x192 picture.)
//
// Cores: 0 = the emulator (60 frames a second, paced by the sound ring), sound + cart power interrupt, console.
// 1 = Game Boy writes (one interrupt empties the write FIFO; a lower one packs and publishes frames).
// The emulator keeps each line's 32-color palette with its pixels (games change colors mid-frame), three frames
// in turn; core 1 packs the newest complete one.
//
// Buttons: D-pad; B = button 1, A = button 2 (the same places); Start = Start.
// Sound: the SN76489 at 32 kHz, mixed to mono, on the VIN PWM with TPDF dither and noise shaping.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/sync.h"
#include "pico/stdio_usb.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/qmi.h"
#include "gbbus.pio.h"
#include "hicolor.h"
#include "shared.h"                              // SMS Plus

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
#define AUDIO_RATE 32000
#define CRUMB(n) (watchdog_hw->scratch[5] = (n))   // where the main loop is (kept across a watchdog reboot)

// ---------------------------------------------------------------- cart memory (served to the Game Boy)

static uint8_t gb_mem[0x8000] __attribute__((aligned(0x10000)));
#define READY_ADDR   0x3ff0
#define PALETTE_ADDR 0x3f80
extern const uint8_t display_rom[0x4000];    // gbrom.S: the Doom display ROM, retitled
extern const uint8_t game_rom[];             // gbrom.S: the game
extern const uint32_t game_rom_size;

#define BUS_PIO_ADDR pio1
#define BUS_PIO_DATA pio0
static const uint SM_ADDR = 0, SM_WR = 1, SM_DATA = 0, SM_OE = 1;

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
    int dma_b = dma_claim_unused_channel(true);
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

// ---------------------------------------------------------------- emulated frames: three in turn

typedef struct {
    uint8_t idx[144][160];                   // palette index per pixel
    uint16_t pal[144][32];                   // the palette each line was drawn with: 4 bits r, g, b (b high)
} ggframe_t;
static ggframe_t frames[3];
static int f_draw = 0, f_latest = -1, f_reading = -1;
static uint32_t f_seq;                       // frames completed
static spin_lock_t *f_lock;
static uint16_t cur_pal[32];

static void f_publish(void) {                // core 0, after line 143
    uint32_t s = spin_lock_blocking(f_lock);
    f_latest = f_draw;
    f_seq++;
    for (int i = 0; i < 3; i++) if (i != f_latest && i != f_reading) { f_draw = i; break; }
    spin_unlock(f_lock, s);
}

static int f_acquire(uint32_t *seq) {         // core 1
    uint32_t s = spin_lock_blocking(f_lock);
    f_reading = f_latest;
    if (seq) *seq = f_seq;
    spin_unlock(f_lock, s);
    return f_reading;
}

static void f_release(void) {
    uint32_t s = spin_lock_blocking(f_lock);
    f_reading = -1;
    spin_unlock(f_lock, s);
}

// SMS Plus callbacks (core 0)
void __not_in_flash_func(sms_render_line)(int line, const uint8_t *buffer) {
    CRUMB(0x100 + (uint32_t)line);
    int y = line - 24;                       // the Game Gear screen: lines 24-167 of the 192
    if (y < 0 || y >= 144) return;
    ggframe_t *f = &frames[f_draw];
    if (buffer) memcpy(f->idx[y], buffer + 48, 160);   // (columns 48-207 of the 256)
    else memset(f->idx[y], 0, 160);
    memcpy(f->pal[y], cur_pal, sizeof cur_pal);
    if (y == 143) f_publish();
}

void __not_in_flash_func(sms_palette_syncGG)(int index) {   // Game Gear: 12-bit colors
    uint8_t lo = vdp.cram[(index << 1) | 0], hi = vdp.cram[(index << 1) | 1];
    cur_pal[index] = (uint16_t)((lo & 15) | (lo >> 4) << 4 | (hi & 15) << 8);
}

void __not_in_flash_func(sms_palette_sync)(int index) {     // Master System: 6-bit colors
    uint8_t c = vdp.cram[index];
    cur_pal[index] = (uint16_t)(((c & 3) * 5) | ((c >> 2 & 3) * 5) << 4 | ((c >> 4 & 3) * 5) << 8);
}

void sms_palette_syncSG(int index) {          // SG-1000 (not expected here): gray steps
    cur_pal[index] = (uint16_t)(((index & 15) * 0x111));
}

void system_load_sram(void) {}                // (no saves: battery RAM starts empty)
void *frens_f_malloc(size_t size) { return malloc(size); }
void frens_f_free(void *p) { free(p); }
FRESULT f_write(FIL *fp, const void *buf, UINT n, UINT *written) { (void)fp; (void)buf; (void)n; *written = 0; return 1; }
FRESULT f_read(FIL *fp, void *buf, UINT n, UINT *read) { (void)fp; (void)buf; (void)n; *read = 0; return 1; }

// The newest frame's 8 lines from y0 as RGB (core 1)
static void __not_in_flash_func(frame_rgb)(const ggframe_t *f, int y0, int n, uint8_t rows[][160][3]) {
    for (int y = 0; y < n; y++) {
        const uint16_t *pal = f->pal[y0 + y];
        const uint8_t *idx = f->idx[y0 + y];
        uint8_t *d = rows[y][0];
        for (int x = 0; x < 160; x++, d += 3) {
            uint16_t c = pal[idx[x] & 31];
            d[0] = (uint8_t)((c & 15) * 17);
            d[1] = (uint8_t)((c >> 4 & 15) * 17);
            d[2] = (uint8_t)((c >> 8 & 15) * 17);
        }
    }
}

static uint8_t rows[8][160][3];
static uint32_t packed_seq = 0xffffffff;
static uint32_t pack_us;

// CGB: pack the newest frame into buf (if there is a newer one than last time); false if none yet
static bool __not_in_flash_func(pack_cgb)(uint8_t *buf) {
    uint32_t seq;
    int f = f_acquire(&seq);
    if (f < 0) { f_release(); return false; }
    if (seq != packed_seq) {
        uint32_t t0 = time_us_32();
        for (int ty = 0; ty < 18; ty++) {
            frame_rgb(&frames[f], ty * 8, 8, rows);
            hicolor_tile_row(buf, ty, (const uint8_t (*)[160][3])rows);
        }
        packed_seq = seq;
        pack_us = time_us_32() - t0;
    }
    f_release();
    return true;
}

static void __not_in_flash_func(pack_dmg)(uint8_t *buf) {
    int f = f_acquire(NULL);
    if (f < 0) { memset(buf, 0, GB_DMG_BYTES); f_release(); return; }
    for (int gy = 0; gy < 72; gy++) {
        frame_rgb(&frames[f], gy * 2, 2, rows);
        dmg_gray_line(buf, gy, rows[0][0], rows[1][0]);
    }
    f_release();
}

// ---------------------------------------------------------------- cart power

static volatile bool cart_power, want_reset;
static volatile uint32_t vcc_mv, starts;

static void cart_start(void) {               // from the pace interrupt
    gb_mem[READY_ADDR] = 0;
    want_reset = true;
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

// ---------------------------------------------------------------- Game Boy writes, frame requests (core 1)

static volatile uint8_t buttons;
static volatile uint32_t writes, requests;
static volatile uint16_t req_q[16];          // frame number, | 0x100 for a DMG frame
static volatile uint32_t req_head, req_tail, req_lost;
static uint render_irq_num;
#define WR_IRQ_SOURCE (PIO_INTR_SM0_RXNEMPTY_BITS << SM_WR)

static void __not_in_flash_func(wr_irq)(void) {
    PIO pa = BUS_PIO_ADDR;
    while (!(pa->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WR)))) {
        uint32_t w = pa->rxf[SM_WR];
        uint32_t a = w & 0xf000, d = (w >> 16) & 0xff;
        writes++;
        if ((w & 0xff00) == 0x3800) continue;   // the ROM's diagnostics
        if (a == 0x2000) buttons = (uint8_t)d;
        else if (a == 0x3000) {              // 31xx: DMG frame
            if (req_head - req_tail < 16) req_q[req_head++ & 15] = (uint16_t)(d | (w & 0x100));
            else req_lost++;
        }
    }
    if (req_head != req_tail) irq_set_pending(render_irq_num);
}

static void __not_in_flash_func(render_irq)(void) {
    static uint8_t ahead[GB_HC_BYTES];       // the next CGB frame, packed ahead
    static bool have_ahead;
    static const uint16_t PAL_BUF[3] = {0x2900, 0x5900, 0x6700};   // line palettes: 3 buffers in turn
    static int pal_next;
    while (req_tail != req_head) {
        uint16_t q = req_q[req_tail & 15];
        req_tail++;
        int req = q & 0xff;
        if (q & 0x100) {                     // DMG: straight into buffer n & 1
            pack_dmg(gb_mem + 0x4000 + (req & 1) * 0x2000);
            __dmb();
            gb_mem[READY_ADDR] = (uint8_t)req;
        } else {                             // CGB: publish the frame packed ahead, then pack the next
            if (!have_ahead) have_ahead = pack_cgb(ahead);
            if (!have_ahead) memset(ahead, 0, sizeof ahead);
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
            have_ahead = pack_cgb(ahead) || have_ahead;
        }
        requests++;
    }
}

static void core1_main(void) {
    render_irq_num = (uint)user_irq_claim_unused(true);
    irq_set_exclusive_handler(render_irq_num, render_irq);
    irq_set_priority(render_irq_num, 0xc0);
    irq_set_enabled(render_irq_num, true);
    irq_set_exclusive_handler(PIO1_IRQ_0, wr_irq);
    irq_set_priority(PIO1_IRQ_0, 0x80);
    hw_set_bits(&BUS_PIO_ADDR->inte0, WR_IRQ_SOURCE);
    irq_set_enabled(PIO1_IRQ_0, true);
    while (true) __wfi();
}

// ---------------------------------------------------------------- sound + cart power (core 0, PWM wrap interrupt)

#define RING_N 4096
static int16_t ring[RING_N];                 // mono
static volatile uint32_t ring_r, ring_w;     // free-running
static volatile uint32_t underruns;
static int gain16 = 32;                      // 16 = 1x (the SN76489 mix is quiet)
static uint vin_slice;

uint32_t *irq_frame;                  // the interrupted code's exception frame (pc at [6])

void __attribute__((used)) __not_in_flash_func(pace_irq_c)(void) {
    pwm_hw->intr = 1u << PACE_SLICE;
    static uint32_t rng = 1, tick, off_count;
    static int err;
    int m = 0;
    uint32_t r = ring_r;
    if (r != ring_w) {
        m = ring[r & (RING_N - 1)] * gain16 >> 4;
        if (m > 32767) m = 32767; else if (m < -32768) m = -32768;
        ring_r = r + 1;
    } else if (cart_power) {
        underruns++;
    }
    rng = rng * 1664525u + 1013904223u;
    int dither = (int)((rng >> 24) & 0xff) - (int)((rng >> 16) & 0xff);
    int y = 128 * 256 + m * 126 / 128 + err + dither;
    int v = (y + 128) >> 8;
    if (v < 0) v = 0; else if (v > 255) v = 255;
    err = y - v * 256;
    if (err > 256) err = 256; else if (err < -256) err = -256;
    pwm_hw->slice[vin_slice].cc = (uint32_t)v;

    if (++tick >= AUDIO_RATE / 1000) {       // 1 kHz: cart VCC
        tick = 0;
        watchdog_hw->scratch[6] = irq_frame[6];  // where the interrupted code is, for a hang (kept across a reboot)
        watchdog_hw->scratch[7] = irq_frame[5];
        uint32_t mv = (adc_hw->result & 0xfff) * 6600u / 4095u;
        vcc_mv = mv;
        if (!cart_power) {
            if (mv > VCC_ON_MV) cart_start();
        } else {
            off_count = mv < VCC_OFF_MV ? off_count + 1 : 0;
            if (off_count >= VCC_OFF_MS) { off_count = 0; cart_stop(); }
        }
        static uint32_t led;
        if (++led >= (cart_power ? 100u : 500u)) { led = 0; gpio_xor_mask64(1ull << PIN_LED); }
    }
}

void __attribute__((naked)) __not_in_flash_func(pace_irq)(void) {   // passes the exception frame to pace_irq_c
    __asm volatile("mov r0, sp\n ldr r1, =irq_frame\n str r0, [r1]\n push {r4, lr}\n bl pace_irq_c\n pop {r4, pc}\n");
}

static void audio_init(void) {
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

// ---------------------------------------------------------------- the emulator (core 0)

static uint32_t emu_frames, emu_us_max, emu_us_sum;

static void emu_frame(void) {
    uint8_t b = buttons;                     // 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down
    int pad = 0;
    if (b & 0x40) pad |= INPUT_UP;
    if (b & 0x80) pad |= INPUT_DOWN;
    if (b & 0x20) pad |= INPUT_LEFT;
    if (b & 0x10) pad |= INPUT_RIGHT;
    if (b & 0x02) pad |= INPUT_BUTTON1;
    if (b & 0x01) pad |= INPUT_BUTTON2;
    input.pad[0] = pad;
    input.system = (b & 0x08) ? (IS_GG ? INPUT_START : INPUT_PAUSE) : 0;
    uint32_t t0 = time_us_32();
    sms_frame(0);
    uint32_t dt = time_us_32() - t0;
    if (dt > emu_us_max) emu_us_max = dt;
    emu_us_sum += dt;
    uint32_t w = ring_w;
    for (int i = 0; i < snd.bufsize; i++) ring[w++ & (RING_N - 1)] = (int16_t)((snd.buffer[0][i] + snd.buffer[1][i]) >> 1);
    ring_w = w;
    emu_frames++;
}

// ---------------------------------------------------------------- diagnostics, console

#define DIAG_MAGIC 0xd1a90005u
static uint32_t diag_kind, diag_pc, diag_lr, diag_stage;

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
    else if (diag_kind == 1) printf("LAST CRASH: watchdog (main loop stuck > 3 s at %lx: 1 emulator, 2 console, "
                                    "1xx emulated line xx); interrupted pc %08lx lr %08lx\n",
                                    (unsigned long)diag_stage, (unsigned long)diag_pc, (unsigned long)diag_lr);
}

static void status(void) {
    diag_print();
    printf("game: %lu KB (%s), %lu frames, emulation %lu us/frame avg, %lu max (budget 16667), clk_sys %lu MHz\n",
           (unsigned long)(game_rom_size / 1024), IS_GG ? "Game Gear" : "Master System", (unsigned long)emu_frames,
           (unsigned long)(emu_frames ? emu_us_sum / emu_frames : 0), (unsigned long)emu_us_max,
           (unsigned long)(clock_get_hz(clk_sys) / 1000000));
    printf("cart VCC %lu mV, Game Boy %s (%lu starts), buttons %02x, %lu writes, %lu frames shown (pack %lu us), "
           "%lu requests lost, audio ring %ld, underruns %lu, volume %d/16\n", (unsigned long)vcc_mv,
           cart_power ? "running" : "off", (unsigned long)starts, buttons, (unsigned long)writes,
           (unsigned long)requests, (unsigned long)pack_us, (unsigned long)req_lost, (long)(ring_w - ring_r),
           (unsigned long)underruns, gain16);
    emu_us_max = 0;
}

static void help(void) {
    printf("mGB cart Game Gear: s status, +/- volume, r reset the game, R reset the Game Boy, l last crash, h help\n");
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
int main(void) {
    pins_init();
    if (watchdog_caused_reboot() || watchdog_hw->scratch[4] == DIAG_MAGIC) {
        diag_kind = watchdog_hw->scratch[4] == DIAG_MAGIC ? 2 : 1;
        diag_pc = watchdog_hw->scratch[6];
        diag_lr = watchdog_hw->scratch[7];
        diag_stage = watchdog_hw->scratch[5];
    }
    watchdog_hw->scratch[4] = 0;
    // 250 MHz at 1.20 V, flash slowed to clk_sys / 3 first (as the Doom firmware)
    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(2);
    hw_write_masked(&qmi_hw->m[0].timing,
                    ((3u << QMI_M0_TIMING_CLKDIV_LSB) & QMI_M0_TIMING_CLKDIV_BITS) |
                    ((2u << QMI_M0_TIMING_RXDELAY_LSB) & QMI_M0_TIMING_RXDELAY_BITS),
                    QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
    set_sys_clock_khz(250000, true);
    stdio_init_all();
    // USB first, then a moment with only USB running: even a crash loop later leaves the console up long enough
    // to read what happened (and for a 1200 baud touch). Longer after a crash.
    uint32_t t0 = to_ms_since_boot(get_absolute_time()), wait = diag_kind ? 5000 : 2000;
    bool shown = false;
    while (to_ms_since_boot(get_absolute_time()) - t0 < wait) {
        if (diag_kind && !shown && stdio_usb_connected()) { sleep_ms(100); diag_print(); shown = true; }
        tight_loop_contents();
    }

    memset(gb_mem, 0, sizeof gb_mem);
    memcpy(gb_mem, display_rom, 0x1000);
    gb_gray_palettes(gb_mem + PALETTE_ADDR);
    f_lock = spin_lock_init(spin_lock_claim_unused(true));

    load_rom((uintptr_t)game_rom, (int)game_rom_size, TYPE_GG);
    system_init(AUDIO_RATE);
    system_reset();

    bus_start();
    multicore_launch_core1(core1_main);

    adc_init();                              // free-running on the VCC sense input
    adc_gpio_init(PIN_VSENSE);
    adc_select_input(PIN_VSENSE - 40);
    adc_run(true);
    audio_init();

    watchdog_enable(3000, true);
    bool was_connected = false;
    uint32_t banner_at = 0;
    while (true) {
        watchdog_update();
        CRUMB(1);
        if (cart_power) {
            if (want_reset) {
                want_reset = false;
                system_reset();
                ring_w = ring_r;
            }
            if (ring_w - ring_r < 2u * (uint32_t)snd.bufsize) emu_frame();   // keep ~2 frames of sound queued
        }
        CRUMB(2);
        bool conn = stdio_usb_connected();
        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (conn && !was_connected) banner_at = now + 50;
        if (banner_at && (int32_t)(now - banner_at) >= 0) {
            banner_at = 0;
            status();
            help();
        }
        was_connected = conn;
        int c = getchar_timeout_us(0);
        switch (c) {
        case 's': status(); break;
        case '+': if (gain16 < 96) gain16 += 4; printf("volume %d/16\n", gain16); break;
        case '-': if (gain16 > 4) gain16 -= 4; printf("volume %d/16\n", gain16); break;
        case 'r': want_reset = true; printf("game reset\n"); break;
        case 'R':
            if (cart_power) { cart_stop(); sleep_ms(200); cart_start(); printf("Game Boy reset\n"); }
            break;
        case 'l': diag_print(); break;
        case 'h': case '?': help(); break;
        default: break;
        }
    }
}
