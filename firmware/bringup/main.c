// mGB cart bring-up firmware (rev A board test).
//
// ROM mode (default): core 1 serves a 32 KB no-mapper ROM (firmware/testrom, embedded at build time) from RAM.
// When cart VCC comes up: OE high, then reset released (FW-R5). When it drops: reset held, OE low.
// Core 1 polls the bus from RAM with no interrupts (FW-B1) and drives D0-D7 only while /RD is low, /WR is high
// and A15 is low (a ROM read, FW-B2). Normal-speed bus only; no PIO yet.
//
// Passive mode ('b'): OE stays low and the Game Boy stays in reset, as in the first bring-up build.
// GPIO0-28 are always inputs with no pulls except D0-D7 while the engine drives them (FW-P3).
//
// USB CDC console (FPC adapter), single-key commands:
//   s  status: chip, cart VCC, /RST sense, reset hold, MIDI counters
//   g  snapshot of the bus pins
//   w  bus watch: sample the bus for 500 ms (releases reset for the window if it is held)
//   b  toggle ROM mode / passive mode
//   r  reset the Game Boy (ROM mode: 200 ms pulse, reboots the ROM) / toggle the reset hold (passive mode)
//   t  toggle a 440 Hz test tone on the VIN PWM (GPIO34); off = 50% duty (silence)
//   m  toggle the DIN MIDI monitor (hex dump of bytes on GPIO33, active sensing and clock only counted)
//   h  help
// LED (GPIO39): slow blink = no cart VCC, fast blink = cart VCC valid.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/uart.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/sysinfo.h"

// Pin map: SPEC 4.5
#define PIN_A0      0
#define PIN_D0      16
#define PIN_WR      24
#define PIN_RD      25
#define PIN_CS      26
#define PIN_CLK     27
#define PIN_RST     28   // /RST sense
#define PIN_OE      29   // TXS0108E OE, 5.1k pull-down
#define PIN_RSTHOLD 30   // BSS138 gate: high = Game Boy held in reset
#define PIN_MIDI_RX 33   // UART0 RX from TLP2361
#define PIN_VINPWM  34
#define PIN_LED     39
#define PIN_VSENSE  44   // ADC4, cart VCC / 2

#define VCC_ON  4.4f     // hysteresis around the 4.3 V threshold (FW-B6)
#define VCC_OFF 4.2f

static bool tone_on, midi_mon = true, hold = true, cart_power, rom_mode = true;
static uint32_t midi_bytes, midi_sense, midi_clock;

// ---------------------------------------------------------------- bus engine (core 1)

extern const uint8_t gbrom[], gbrom_end[];   // gbrom.S: the test ROM, placed in .data (RAM)

static void __not_in_flash_func(bus_engine)(void) {
    const uint32_t RD = 1u << PIN_RD, WR = 1u << PIN_WR, A15 = 1u << 15, DM = 0xffu << PIN_D0;
    const uint8_t *rom = gbrom;
    while (true) {
        uint32_t s = sio_hw->gpio_in;
        if ((s & (RD | WR | A15)) == WR) {                          // /RD low, /WR high, A15 low: ROM read
            uint32_t d = (uint32_t)rom[s & 0x7fff] << PIN_D0;
            sio_hw->gpio_togl = (sio_hw->gpio_out ^ d) & DM;         // touch only D0-D7
            sio_hw->gpio_oe_set = DM;
        } else {
            sio_hw->gpio_oe_clr = DM;
        }
    }
}

// ---------------------------------------------------------------- helpers

static float cart_vcc(void) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    return (sum / 16.0f) * 3.3f / 4095.0f * 2.0f;
}

static void set_hold(bool on) {
    hold = on;
    gpio_put(PIN_RSTHOLD, on);
}

// ROM mode bring-up order (FW-R5): engine already running, then OE high, then reset released.
static void cart_start(void) {
    gpio_put(PIN_OE, 1);
    sleep_us(100);
    set_hold(false);
}

static void cart_stop(void) {
    set_hold(true);
    gpio_put(PIN_OE, 0);
}

static void status(void) {
    uint ver = rp2350_rom_version();   // 2 = A2, 3 = A3, 4 = A4 (chip_version reads 3 for both A3 and A4)
    bool qfn60 = sysinfo_hw->package_sel & 1;
    float v = cart_vcc();
    printf("\nmGB bring-up | RP2350%s stepping A%u | %lu MHz\n", qfn60 ? "A (QFN-60?!)" : "B", ver,
           (unsigned long)(clock_get_hz(clk_sys) / 1000000));
    printf("cart VCC   %.2f V  (%s)\n", v, v > VCC_ON ? "valid" : v < 1.0f ? "absent" : "LOW");
    printf("mode       %s (%u byte ROM)\n", rom_mode ? "ROM: serving the test ROM" : "passive: data bus never driven",
           (unsigned)(gbrom_end - gbrom));
    printf("/RST sense %s     reset hold %s     OE %s\n", gpio_get(PIN_RST) ? "high" : "low ",
           hold ? "ON " : "off", gpio_get(PIN_OE) ? "high" : "low");
    printf("VIN tone   %s     MIDI monitor %s  bytes %lu (active sense %lu, clock %lu)\n",
           tone_on ? "440 Hz" : "off   ", midi_mon ? "on " : "off", (unsigned long)midi_bytes,
           (unsigned long)midi_sense, (unsigned long)midi_clock);
}

static void help(void) {
    printf("keys: s status, g bus snapshot, w bus watch (500 ms), b ROM/passive mode, r reset, t VIN tone, "
           "m MIDI monitor, h help\n");
}

static void snapshot(void) {
    uint32_t s = gpio_get_all();
    printf("A=%04lx D(3.3V side, undriven)=%02lx /WR=%lu /RD=%lu /CS=%lu CLK=%lu /RST=%lu\n",
           (unsigned long)(s & 0xffff), (unsigned long)((s >> PIN_D0) & 0xff), (unsigned long)((s >> PIN_WR) & 1),
           (unsigned long)((s >> PIN_RD) & 1), (unsigned long)((s >> PIN_CS) & 1),
           (unsigned long)((s >> PIN_CLK) & 1), (unsigned long)((s >> PIN_RST) & 1));
}

// ---------------------------------------------------------------- bus watch

static uint8_t seen[0x10000 / 8];   // addresses read (/RD low, /WR high, stable for 2 samples)

static void print_ranges(void) {
    int n = 0, start = -1;
    for (int a = 0; a <= 0x10000; a++) {
        bool on = a < 0x10000 && (seen[a >> 3] >> (a & 7) & 1);
        if (on && start < 0) start = a;
        if (!on && start >= 0) {
            if (n < 24) printf("  %04x-%04x (%d)\n", start, a - 1, a - start);
            n++;
            start = -1;
        }
    }
    if (n > 24) printf("  ... %d ranges in all\n", n);
    if (!n) printf("  (none)\n");
}

static int count_seen(int lo, int hi) {
    int n = 0;
    for (int a = lo; a <= hi; a++) n += seen[a >> 3] >> (a & 7) & 1;
    return n;
}

static void bus_watch(uint32_t ms) {
    float v = cart_vcc();
    if (v < VCC_ON) {
        printf("bus watch needs the Game Boy on (cart VCC %.2f V)\n", v);
        return;
    }
    const uint32_t RD = 1u << PIN_RD, WR = 1u << PIN_WR, CS = 1u << PIN_CS, CLK = 1u << PIN_CLK;
    const uint32_t BUS = 0x1fffffff;   // GPIO0-28
    uint32_t toggled = 0, rd_fall = 0, wr_fall = 0, cs_fall = 0, clk_rise = 0, samples = 0;
    uint32_t a1 = 0, a0 = 0;           // address bits seen 1 / seen 0 during reads
    memset(seen, 0, sizeof seen);

    uint32_t first = gpio_get_all() & BUS, prev = first;
    bool was_held = hold;
    printf("%s for %lu ms...\n", was_held ? "releasing reset" : "watching", (unsigned long)ms);
    set_hold(false);
    uint32_t t0 = time_us_32();
    while (true) {
        uint32_t s = gpio_get_all() & BUS, d = s ^ prev;
        if (d) {
            toggled |= d;
            if ((d & RD) && !(s & RD)) rd_fall++;
            if ((d & WR) && !(s & WR)) wr_fall++;
            if ((d & CS) && !(s & CS)) cs_fall++;
            if ((d & CLK) && (s & CLK)) clk_rise++;
        }
        if (!(s & RD) && (s & WR) && !(d & (0xffff | RD | WR))) {
            uint32_t a = s & 0xffff;
            seen[a >> 3] |= 1u << (a & 7);
            a1 |= a;
            a0 |= ~a & 0xffff;
        }
        prev = s;
        if ((++samples & 0x3ff) == 0 && time_us_32() - t0 > ms * 1000) break;
    }
    if (was_held) set_hold(true);
    uint32_t us = time_us_32() - t0;

    printf("%lu samples in %lu us (%.1f MS/s)\n", (unsigned long)samples, (unsigned long)us, samples / (float)us);
    printf("edges: /RD %lu  /WR %lu  /CS %lu  CLK %lu (CLK ~%.2f MHz, may undercount)\n", (unsigned long)rd_fall,
           (unsigned long)wr_fall, (unsigned long)cs_fall, (unsigned long)clk_rise, clk_rise / (float)us);
    printf("/RST sense: %s before, %s at end of watch\n", (first >> PIN_RST) & 1 ? "high" : "low",
           (prev >> PIN_RST) & 1 ? "high" : "low");
    printf("pins that moved:\n  ");
    for (int i = 0; i < 16; i++) printf("A%-2d%s ", i, toggled >> i & 1 ? "*" : "-");
    printf("\n  /WR%s /RD%s /CS%s CLK%s /RST%s   (* moved, - stuck)\n", toggled & WR ? "*" : "-",
           toggled & RD ? "*" : "-", toggled & CS ? "*" : "-", toggled & CLK ? "*" : "-",
           toggled >> PIN_RST & 1 ? "*" : "-");
    printf("address bits during reads (1 = seen high and low): ");
    for (int i = 15; i >= 0; i--) printf("%c%s", (a1 & a0) >> i & 1 ? '1' : '0', i % 4 == 0 && i ? "_" : "");
    printf("\nlogo 0104-0133: %d/48 read   header 0134-014d: %d/26 read\n", count_seen(0x104, 0x133),
           count_seen(0x134, 0x14d));
    printf("address ranges read:\n");
    print_ranges();
    if (was_held)
        printf("Game Boy held in reset again. With no ROM served it stops at the logo check; power-cycle it to rerun.\n");
}

// ---------------------------------------------------------------- VIN tone

static const uint8_t sine64[64] = {
    128, 140, 153, 165, 177, 188, 199, 209, 218, 226, 234, 240, 245, 250, 253, 254,
    255, 254, 253, 250, 245, 240, 234, 226, 218, 209, 199, 188, 177, 165, 153, 140,
    128, 116, 103,  91,  79,  68,  57,  47,  38,  30,  22,  16,  11,   6,   3,   2,
      1,   2,   3,   6,  11,  16,  22,  30,  38,  47,  57,  68,  79,  91, 103, 116};
static uint32_t phase, phase_inc;
static uint pwm_slice;
static struct repeating_timer tone_timer;

static bool tone_tick(struct repeating_timer *t) {
    (void)t;
    phase += phase_inc;
    pwm_set_gpio_level(PIN_VINPWM, tone_on ? sine64[phase >> 26] : 128);
    return true;
}

static void tone_init(void) {
    gpio_set_function(PIN_VINPWM, GPIO_FUNC_PWM);
    pwm_slice = pwm_gpio_to_slice_num(PIN_VINPWM);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_wrap(&c, 255);          // 150 MHz / 256 = 586 kHz carrier
    pwm_init(pwm_slice, &c, true);
    pwm_set_gpio_level(PIN_VINPWM, 128);
    const int32_t period_us = 31;          // ~32.26 kHz sample rate
    phase_inc = (uint32_t)(440.0 * 4294967296.0 * period_us / 1e6);
    add_repeating_timer_us(-period_us, tone_tick, NULL, &tone_timer);
}

// ---------------------------------------------------------------- MIDI

static void midi_poll(void) {
    static int col;
    while (uart_is_readable(uart0)) {
        uint8_t b = uart_getc(uart0);
        midi_bytes++;
        if (b == 0xfe) { midi_sense++; continue; }
        if (b == 0xf8) { midi_clock++; continue; }
        if (!midi_mon) continue;
        if (b & 0x80 || col >= 16) { printf("\nMIDI:"); col = 0; }
        printf(" %02x", b);
        col++;
    }
}

// ---------------------------------------------------------------- main

static void pins_init(void) {
    for (uint p = 0; p <= PIN_RST; p++) {   // bus: inputs, no pulls
        gpio_init(p);
        gpio_disable_pulls(p);
    }
    for (uint p = PIN_D0; p < PIN_D0 + 8; p++) {   // D0-D7: driven only by the bus engine
        gpio_set_slew_rate(p, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(p, GPIO_DRIVE_STRENGTH_8MA);
    }
    gpio_init(PIN_OE);                      // OE low first, then reset hold
    gpio_put(PIN_OE, 0);
    gpio_set_dir(PIN_OE, GPIO_OUT);
    gpio_init(PIN_RSTHOLD);
    set_hold(true);
    gpio_set_dir(PIN_RSTHOLD, GPIO_OUT);

    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);

    adc_init();
    adc_gpio_init(PIN_VSENSE);
    adc_select_input(PIN_VSENSE - 40);

    uart_init(uart0, 31250);
    gpio_set_function(PIN_MIDI_RX, GPIO_FUNC_UART);
}

int main(void) {
    pins_init();                            // before stdio: the bus must be safe immediately
    multicore_launch_core1(bus_engine);     // runs from RAM; harmless while OE is low
    stdio_init_all();
    tone_init();

    bool was_connected = false;
    uint32_t last_vcc = 0, last_led = 0;
    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());

        bool conn = stdio_usb_connected();
        if (conn && !was_connected) {
            sleep_ms(50);
            status();
            help();
        }
        was_connected = conn;

        if (now - last_vcc >= 50) {
            last_vcc = now;
            float v = cart_vcc();
            if (!cart_power && v > VCC_ON) {
                cart_power = true;
                if (rom_mode) cart_start();
                printf("\ncart VCC up: %.2f V%s\n", v, rom_mode ? ", ROM served, reset released" : "");
            } else if (cart_power && v < VCC_OFF) {
                cart_power = false;
                cart_stop();
                printf("\ncart VCC down: %.2f V\n", v);
            }
        }

        if (now - last_led >= (cart_power ? 100u : 500u)) {
            last_led = now;
            gpio_xor_mask64(1ull << PIN_LED);
        }

        midi_poll();

        int c = getchar_timeout_us(0);
        switch (c) {
        case 's': status(); break;
        case 'g': snapshot(); break;
        case 'w': bus_watch(500); break;
        case 'b':
            rom_mode = !rom_mode;
            cart_stop();
            if (rom_mode && cart_power) cart_start();
            printf("%s\n", rom_mode ? "ROM mode" : "passive mode: OE low, reset held");
            break;
        case 'r':
            if (rom_mode) {
                if (!cart_power) { printf("no cart VCC\n"); break; }
                set_hold(true);
                sleep_ms(200);
                set_hold(false);
                printf("Game Boy reset\n");
            } else {
                set_hold(!hold);
                printf("reset hold %s\n", hold ? "ON" : "off (Game Boy running, no ROM served)");
            }
            break;
        case 't': tone_on = !tone_on; printf("VIN tone %s\n", tone_on ? "440 Hz" : "off"); break;
        case 'm': midi_mon = !midi_mon; printf("MIDI monitor %s\n", midi_mon ? "on" : "off"); break;
        case 'h': case '?': help(); break;
        default: break;
        }
    }
}
