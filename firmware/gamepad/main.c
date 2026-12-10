// mGB cart gamepad firmware: the Game Boy as a USB game controller and speaker.
//
// USB (composite): a UAC2 48 kHz stereo speaker played on VIN (firmware/bringup/usb_audio.c), a game controller
// speaking the wired Switch Pro Controller protocol (procon.c; recognised by iOS / iPadOS / macOS / Switch /
// SDL), and the CDC console.
//
// Cart: the PIO + DMA bus engine (firmware/doom/src/gbbus.pio) serves gbrom/pad_gb.asm from RAM. The ROM
// writes the joypad to $2000 whenever it changes (captured by the gb_wr state machine, drained here), and shows
// a 20 x 18 text screen that this firmware keeps at $3C00.
//
// Buttons: A, B, D-pad as themselves, Select = X, Start = Y. Console k: the D-pad also drives the left
// stick.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/stdio_usb.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "hardware/structs/busctrl.h"
#include "tusb.h"
#include "gbbus.pio.h"
#include "usb_audio.h"
#include "procon.h"

#define PIN_A0      0
#define PIN_D0      16
#define PIN_WR      24
#define PIN_RST     28   // /RST sense
#define PIN_OE      29   // TXS0108E OE, 5.1k pull-down
#define PIN_RSTHOLD 30   // BSS138 gate: high = Game Boy held in reset
#define PIN_VINPWM  34
#define PIN_LED     39
#define PIN_VSENSE  44   // ADC4, cart VCC / 2

#define SYS_CLOCK_KHZ 200000
#define VCC_ON_MV  4400
#define VCC_OFF_MV 4200
#define VCC_OFF_MS 10

// Game Boy buttons as the ROM sends them
enum { GB_A = 1, GB_B = 2, GB_SELECT = 4, GB_START = 8, GB_RIGHT = 16, GB_LEFT = 32, GB_UP = 64, GB_DOWN = 128 };


// ---------------------------------------------------------------- cart memory, bus

// ROM bank 0 at 0000-3FFF (the switchable bank at 4000-7FFF reads zeros). gb_addr forms (0x2000 | k) << 16 |
// A15..A0 for A14 = 0, so this sits on a 64 KB boundary in the first 512 KB of RAM.
static uint8_t gb_mem[0x8000] __attribute__((aligned(0x10000)));
extern const uint8_t gb_rom[0x4000];         // gbrom.S
#define SCREEN_ADDR 0x3c00
#define COLS 20
#define ROWS 18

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
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);   // 8 deep: the main loop drains it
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

static bool cart_power;
static uint32_t vcc_mv, starts, writes, joy_writes;
static uint8_t gb_buttons;                   // as last sent by the Game Boy
static uint8_t gb_pressed;                   // pressed at any point since the last mapping pass (short taps)

static void cart_start(void) {
    gb_buttons = gb_pressed = 0;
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
    gb_buttons = gb_pressed = 0;
}

static uint32_t read_vcc_mv(void) {
    return (adc_hw->result & 0xfff) * 6600u / 4095u;
}

static void power_task(uint32_t now_ms) {
    static uint32_t last, off_count, led;
    if (now_ms == last) return;
    last = now_ms;
    uint32_t mv = vcc_mv = read_vcc_mv();
    if (!cart_power) {
        if (mv > VCC_ON_MV) cart_start();
    } else {
        off_count = mv < VCC_OFF_MV ? off_count + 1 : 0;
        if (off_count >= VCC_OFF_MS) {
            off_count = 0;
            cart_stop();
        }
    }
    if (++led >= (cart_power ? 100u : 500u)) { led = 0; gpio_xor_mask64(1ull << PIN_LED); }
}

static void writes_task(void) {
    PIO pa = BUS_PIO_ADDR;
    while (!(pa->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + SM_WR)))) {
        uint32_t w = pa->rxf[SM_WR];
        writes++;
        if ((w & 0xf000) == 0x2000 && cart_power) {
            gb_buttons = (uint8_t)(w >> 16);
            gb_pressed |= gb_buttons;
            joy_writes++;
        }
    }
}

// ---------------------------------------------------------------- Game Boy buttons -> controller

static bool stick_mode;
static uint32_t out_buttons;                 // what the controller reports (for the screen)

static void map_task(uint32_t now_ms) {
    static uint32_t last;
    if (now_ms == last) return;              // once per ms
    last = now_ms;

    uint8_t b = gb_buttons | gb_pressed;     // a tap shorter than a pass still counts
    gb_pressed = 0;
    uint32_t o = 0;
    if (b & GB_A) o |= PC_A;
    if (b & GB_B) o |= PC_B;
    if (b & GB_SELECT) o |= PC_X;
    if (b & GB_START) o |= PC_Y;
    if (b & GB_LEFT) o |= PC_LEFT;
    if (b & GB_RIGHT) o |= PC_RIGHT;
    if (b & GB_UP) o |= PC_UP;
    if (b & GB_DOWN) o |= PC_DOWN;

    uint16_t lx = PC_STICK_CENTER, ly = PC_STICK_CENTER;
    if (stick_mode) {
        if (o & PC_LEFT) lx -= PC_STICK_RANGE;
        if (o & PC_RIGHT) lx += PC_STICK_RANGE;
        if (o & PC_UP) ly += PC_STICK_RANGE;     // stick Y: up is positive
        if (o & PC_DOWN) ly -= PC_STICK_RANGE;
    }
    out_buttons = o;
    procon_set(o, lx, ly);
}

// ---------------------------------------------------------------- the Game Boy screen
// Tile numbers (gbrom/mktiles.py): ASCII glyphs, 1-3 meter segments, 4-7 arrows up/down/left/right, 8 rule;
// bit 7 inverts.

enum { T_SEG_OFF = 1, T_SEG_ON, T_SEG_HOT, T_UP, T_DOWN, T_LEFT, T_RIGHT, T_RULE };
#define INV 0x80

static uint8_t screen[ROWS * COLS];          // drawn here, then copied: unchanged cells never flicker

static void put(int row, int col, const char *s, bool inv) {
    for (; *s && col < COLS; s++, col++) screen[row * COLS + col] = (uint8_t)(*s | (inv ? INV : 0));
}

static void tile(int row, int col, uint8_t t, bool inv) {
    screen[row * COLS + col] = (uint8_t)(t | (inv ? INV : 0));
}

static void clear_row(int row) {
    memset(screen + row * COLS, ' ', COLS);
}

static void ui_draw(void) {
    static float level;                      // meter, with a decay
    float p = usb_audio_peak();
    float db = p > 0.0f ? 20.0f * log10f(p) : -100.0f;
    float l = (db + 42.0f) / 42.0f;          // -42..0 dBFS -> 0..1
    if (l < 0) l = 0;
    level = l > level ? l : level * 0.85f;

    for (int r = 0; r < ROWS; r++) clear_row(r);
    put(0, 0, "  mGB CART GAMEPAD  ", true);

    bool mounted = tud_mounted(), audio = usb_audio_active(), pad = procon_streaming();
    put(2, 1, "USB", false);
    put(2, 8, mounted ? "CONNECTED" : tud_connected() ? "STARTING" : "UNPLUGGED", false);
    put(3, 1, "PAD", false);
    put(3, 8, !mounted ? "-" : pad ? "ACTIVE" : "WAITING", false);
    put(4, 1, "AUDIO", false);
    put(4, 8, audio ? "PLAYING" : mounted ? "IDLE" : "-", false);

    const int segs = 18;
    int lit = audio ? (int)(level * segs + 0.5f) : 0;
    for (int i = 0; i < segs; i++)
        tile(6, 1 + i, i >= lit ? T_SEG_OFF : i >= segs - 3 ? T_SEG_HOT : T_SEG_ON, false);

    for (int c = 0; c < COLS; c++) tile(8, c, T_RULE, false);

    uint32_t o = out_buttons;
    tile(11, 4, T_UP, o & PC_UP);
    tile(12, 3, T_LEFT, o & PC_LEFT);
    tile(12, 5, T_RIGHT, o & PC_RIGHT);
    tile(13, 4, T_DOWN, o & PC_DOWN);
    put(11, 15, "A", o & PC_A);
    put(13, 13, "B", o & PC_B);
    put(15, 1, "SELECT:X", o & PC_X);
    put(15, 11, "START:Y", o & PC_Y);
    put(17, 0, stick_mode ? "D-PAD: STICK+DPAD" : "", false);
    memcpy(gb_mem + SCREEN_ADDR, screen, sizeof screen);
}

// ---------------------------------------------------------------- diagnostics, console

#define DIAG_MAGIC 0xd1a90003u
#define CRUMB(n) (watchdog_hw->scratch[5] = (n))
static const char *const STAGES[] = {"?", "tud_task", "usb_audio_task", "procon_task", "cart", "screen",
                                     "console"};
static uint32_t diag_kind, diag_stage, diag_pc, diag_lr;

void __attribute__((used)) hardfault_c(uint32_t *frame) {
    watchdog_hw->scratch[4] = DIAG_MAGIC;
    watchdog_hw->scratch[6] = frame[6];      // stacked PC
    watchdog_hw->scratch[7] = frame[5];      // stacked LR
    watchdog_reboot(0, 0, 0);
    while (true) tight_loop_contents();
}

void __attribute__((naked)) isr_hardfault(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b hardfault_c\n");
}

static void diag_boot(void) {
    if (watchdog_caused_reboot() || watchdog_hw->scratch[4] == DIAG_MAGIC) {
        diag_kind = watchdog_hw->scratch[4] == DIAG_MAGIC ? 2 : 1;
        diag_stage = watchdog_hw->scratch[5];
        diag_pc = watchdog_hw->scratch[6];
        diag_lr = watchdog_hw->scratch[7];
    }
    watchdog_hw->scratch[4] = 0;
    watchdog_hw->scratch[6] = 0;
}

static void diag_print(void) {
    if (!diag_kind) return;
    uint32_t st = diag_stage < sizeof STAGES / sizeof STAGES[0] ? diag_stage : 0;
    if (diag_kind == 2) printf("LAST CRASH: hard fault at pc %08lx lr %08lx (main loop stage: %s)\n",
                               (unsigned long)diag_pc, (unsigned long)diag_lr, STAGES[st]);
    else printf("LAST CRASH: main loop stuck > 3 s in %s, watchdog reboot\n", STAGES[st]);
}

static void help(void) {
    printf("mGB cart gamepad: s status, a audio AGC on/off, k D-pad -> stick on/off, r reset the Game Boy, "
           "l last crash, h help\n");
}

static void status(void) {
    diag_print();
    printf("USB %s; cart VCC %lu mV, Game Boy %s (%lu starts), %lu cart writes (%lu buttons), buttons %02x\n",
           tud_mounted() ? "mounted" : "not mounted", (unsigned long)vcc_mv, cart_power ? "running" : "off",
           (unsigned long)starts, (unsigned long)writes, (unsigned long)joy_writes, gb_buttons);
    procon_status();
    usb_audio_status();
}

// Opening the console at 1200 baud reboots into BOOTSEL (stdio_usb's version is off when the app owns TinyUSB).
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *lc) {
    (void)itf;
    if (lc->bit_rate == 1200) reset_usb_boot(0, 0);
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
    pins_init();                             // before anything else: bus released, Game Boy held in reset
    diag_boot();
    vreg_set_voltage(VREG_VOLTAGE_1_15);
    sleep_ms(2);
    set_sys_clock_khz(SYS_CLOCK_KHZ, true);

    memcpy(gb_mem, gb_rom, 0x4000);
    memset(gb_mem + 0x4000, 0, 0x4000);
    ui_draw();

    tusb_init();
    stdio_init_all();

    gpio_set_function(PIN_VINPWM, GPIO_FUNC_PWM);   // VIN: 8-bit PWM, ~780 kHz
    uint slice = pwm_gpio_to_slice_num(PIN_VINPWM);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_wrap(&c, 255);
    pwm_init(slice, &c, true);
    pwm_set_gpio_level(PIN_VINPWM, 128);
    usb_audio_init(PIN_VINPWM);

    procon_init();
    bus_start();

    adc_init();                              // free-running on the VCC sense input
    adc_gpio_init(PIN_VSENSE);
    adc_select_input(PIN_VSENSE - 40);
    adc_run(true);

    watchdog_enable(3000, true);
    bool was_connected = false;
    uint32_t last_ui = 0;
    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());
        watchdog_update();
        CRUMB(1);
        tud_task();
        CRUMB(2);
        usb_audio_task();
        CRUMB(4);
        writes_task();
        power_task(now);
        map_task(now);
        CRUMB(3);
        procon_task();
        CRUMB(5);
        if (now - last_ui >= 33) {           // the Game Boy shows it every 3 frames
            last_ui = now;
            ui_draw();
        }

        CRUMB(6);
        bool conn = stdio_usb_connected();
        if (conn && !was_connected) {
            sleep_ms(50);
            status();
            help();
        }
        was_connected = conn;
        int ch = getchar_timeout_us(0);
        switch (ch) {
        case 's': status(); break;
        case 'a': usb_audio_toggle_agc(); break;
        case 'k': stick_mode = !stick_mode; printf("D-pad -> left stick %s\n", stick_mode ? "on" : "off"); break;
        case 'l': diag_print(); break;
        case 'r':
            if (cart_power) { cart_stop(); sleep_ms(200); cart_start(); printf("Game Boy reset\n"); }
            else printf("no cart VCC\n");
            break;
        case 'h': case '?': help(); break;
        default: break;
        }
    }
}
