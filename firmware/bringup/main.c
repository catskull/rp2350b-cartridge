// mGB cart bring-up firmware (rev A board test).
//
// ROM mode (default): serves an embedded ROM (mGB, the cart test ROM or the MIDI monitor ROM) from RAM, with
// an MBC1 mapper and save RAM. When cart VCC comes up: OE high, then reset released (FW-R5). When it drops:
// reset held, OE low. Reads are served by PIO + DMA (gbbus.pio, FW-B2); core 1 handles writes and the MIDI
// registers from RAM with no interrupts (FW-B1).
//
// USB audio: the cart is also a UAC2 48 kHz speaker ("mGB Cart"); while macOS plays to it, VIN is that audio
// (usb_audio.c). Otherwise VIN is the synth / test tones / 'p' stream.
//
// MIDI: USB-MIDI (composite with the console) and DIN MIDI (GPIO33) are merged into one 1024-byte FIFO, active
// sensing and SysEx stripped (FW-D1, plus SysEx: see midi_in). For ROMs flagged as MIDI ROMs, core 1 serves the cart register interface at
// 7FF0-7FFF (SPEC 7.1): 7FF0 pops a byte (FD when empty), 7FF1 count, 7FF2 version, 7FF3 status.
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
//   t  toggle a 440 Hz test tone on the VIN PWM (GPIO34); otherwise MIDI channel 6 plays it
//   v  VIN waveform: sine, square, saw, triangle, supersaw, FM, PWM
//   a  toggle the USB audio automatic gain control
//   p  play streamed audio on VIN (sent by firmware/tools/play_audio.py, not typed)
//   o  select the next ROM (saved in flash; takes effect at the next reset or power-up)
//   m  toggle the MIDI monitor (hex dump of USB and DIN MIDI, active sensing and clock only counted)
//   h  help
// LED (GPIO39): slow blink = no cart VCC, fast blink = cart VCC valid.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/bootrom.h"
#include "tusb.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/structs/busctrl.h"
#include "gbbus.pio.h"
#include "usb_audio.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "hardware/vreg.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/sysinfo.h"
#include "hardware/structs/powman.h"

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

// System clock (FW-B3 build-time constant). 200 MHz with a small core-voltage bump shortens the bus engine's
// response for the CGB double-speed bus (~2.1 MHz), which mGB uses. Flash runs at clk_sys / 2 = 100 MHz.
#define SYS_CLOCK_KHZ 200000
#define SYS_VREG      VREG_VOLTAGE_1_15

#define VCC_ON  4.4f     // hysteresis around the 4.3 V threshold (FW-B6)
#define VCC_OFF 4.2f
// Start serving on the first sample above VCC_ON, polled every main-loop pass: consoles that ignore the reset
// hold (the Analogue Pocket) read the cart as soon as they power it.
#define VCC_OFF_MS 10    // ... and below VCC_OFF this long before it stops (ignores short sags)

static bool tone_on, midi_mon = true, hold = true, cart_power, rom_mode = true;
static void vin_status(void);
static void diag_print(void);
static uint32_t usb_bytes, din_bytes, midi_sense, midi_clock, midi_sysex, din_last_ms;

// ---------------------------------------------------------------- bus engine (core 1)

// ROMs embedded at build time (gbrom.S, in .data so they live in RAM: core 1 must not touch flash).
extern const uint8_t rom_mgb[], rom_mgb_end[], rom_mgbvin[], rom_mgbvin_end[], rom_test[], rom_test_end[], rom_midi[], rom_midi_end[];
extern const uint8_t rom_extra[], rom_extra_end[];   // only with build.sh path/to/game.gb
typedef struct { const char *name; const uint8_t *data, *end; bool regs; } rom_t;
static const rom_t ROMS[] = {               // regs: serve the MIDI register interface (FW-D2 "mGB mode")
    {"mGB 1.3.3 (cart MIDI patch)", rom_mgb, rom_mgb_end, true},
    {"mGB 1.3.3 + VIN (NR50 FF)", rom_mgbvin, rom_mgbvin_end, true},
    {"MIDI monitor", rom_midi, rom_midi_end, true},
    {"cart test", rom_test, rom_test_end, false},
#ifdef ROM_EXTRA_NAME
    {ROM_EXTRA_NAME, rom_extra, rom_extra_end, false},   // build.sh path/to/game.gb
#endif
};
#define NROMS (sizeof ROMS / sizeof ROMS[0])
static uint rom_sel = 0;                       // takes effect at the next cart start; saved in flash

// Settings in the last flash sector (well past the ~250 KB image), so the ROM choice survives power loss.
#define SETTINGS_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define SETTINGS_MAGIC  0x6d474231u            // "mGB1"
typedef struct { uint32_t magic, rom_sel, check; } settings_t;

static void settings_load(void) {
    const settings_t *st = (const settings_t *)(XIP_BASE + SETTINGS_OFFSET);
    if (st->magic == SETTINGS_MAGIC && st->check == ~st->rom_sel && st->rom_sel < NROMS) rom_sel = st->rom_sel;
}

// Core 1 and the bus DMA run from RAM, so only core 0 has to stay off flash: interrupts off for the
// ~50 ms erase + program (USB just sees a short stall).
static void settings_save(void) {
    static uint8_t page[FLASH_PAGE_SIZE];
    for (unsigned i = 0; i < sizeof page; i++) page[i] = 0xff;
    settings_t st = {SETTINGS_MAGIC, rom_sel, ~(uint32_t)rom_sel};
    memcpy(page, &st, sizeof st);
    uint32_t irq = save_and_disable_interrupts();
    flash_range_erase(SETTINGS_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(SETTINGS_OFFSET, page, FLASH_PAGE_SIZE);
    restore_interrupts(irq);
}

typedef struct {
    const uint8_t *rom;
    uint32_t banks;                            // 16 KB ROM banks, power of two
    uint32_t ram_size;                         // bytes of save RAM (0, 8 KB or 32 KB)
    bool mbc1;
    bool regs;                                 // MIDI register interface at 7FF0-7FFF
} cart_t;
static cart_t cart;

// MIDI FIFO (FW-D1): core 0 pushes, core 1 pops on a 7FF0 read. Free-running indices.
#define MFIFO_N 1024
static uint8_t mfifo[MFIFO_N];
static volatile uint32_t mfifo_head, mfifo_tail, mfifo_ovf, mfifo_ovf_ack, mfifo_popped;
static volatile uint8_t if_flags;              // 7FF3 bits 0-1, kept up to date by core 0

static void mfifo_push(uint8_t b) {
    uint32_t h = mfifo_head;
    if (h - mfifo_tail >= MFIFO_N) { mfifo_ovf++; return; }
    mfifo[h & (MFIFO_N - 1)] = b;
    __dmb();
    mfifo_head = h + 1;
}

static uint8_t sram[32 * 1024];                // save RAM, kept across Game Boy power cycles while USB powers us
static volatile uint32_t sram_writes;          // written by core 1, read by core 0
static volatile uint32_t first_rd_t, first_rd_a;   // first ROM read since the engine was (re)loaded
static uint32_t start_t;                           // timer at the last cart start
// Read trace (console x): the first TRACE_N ROM reads after the engine is loaded, one entry per address change:
// address | (engine samples the address was held, ~0.1 us each, saturating at 0xffff) << 16.
#define TRACE_N 512
static uint32_t trace[TRACE_N];
static volatile uint32_t trace_n;

// Check the header and fill in cart. Returns an error string, or NULL.
static const char *cart_load(const rom_t *r) {
    size_t len = r->end - r->data;
    if (len < 0x8000) return "ROM smaller than 32 KB";
    uint8_t type = r->data[0x147], rs = r->data[0x148], ra = r->data[0x149];
    if (type > 0x03) return "mapper not supported (ROM only and MBC1 so far)";
    if (rs > 6 || (0x8000u << rs) != len) return "ROM size in header does not match the file";
    static const uint32_t ram_bytes[] = {0, 2048, 8192, 32768};
    if (ra > 3) return "RAM size not supported";
    cart = (cart_t){.rom = r->data, .banks = 2u << rs, .ram_size = (type == 0x02 || type == 0x03) ? ram_bytes[ra] : 0,
                    .mbc1 = type != 0x00, .regs = r->regs};
    return NULL;
}

// ---- PIO + DMA data path (gbbus.pio) ----
// The 64 KB image the A14 = 0 pointers land in: bank 0 (copied) at 0000-3FFF, the live save RAM bank at A000-BFFF.
static uint8_t img[0x10000] __attribute__((aligned(0x10000)));
#define BUS_PIO_ADDR pio1
#define BUS_PIO_DATA pio0
static const uint SM_ADDR = 0, SM_DATA = 0, SM_OE = 1;
static uint off_addr, off_data, off_oe;
static int dma_a = -1, dma_b = -1;
static volatile uint32_t cur_rambank;          // save RAM bank in the image window (core 1 writes)
static bool img_loaded;

static void bus_pio_init(void) {               // once, at boot
    // Patch the image base into gb_addr: img must sit at (0x2000 | k) << 16, k < 8.
    uintptr_t base = (uintptr_t)img >> 16;
    hard_assert((base & ~7u) == 0x2000 && ((uintptr_t)img & 0xffff) == 0);
    static uint16_t prog[32];
    for (uint i = 0; i < gb_addr_program.length; i++) prog[i] = gb_addr_program.instructions[i];
    prog[gb_addr_offset_kset] = (uint16_t)pio_encode_set(pio_y, base & 7);
    pio_program_t pp = gb_addr_program;
    pp.instructions = prog;
    off_addr = pio_add_program(BUS_PIO_ADDR, &pp);
    off_data = pio_add_program(BUS_PIO_DATA, &gb_data_program);
    off_oe = pio_add_program(BUS_PIO_DATA, &gb_oe_program);
    for (uint p = PIN_D0; p < PIN_D0 + 8; p++) pio_gpio_init(BUS_PIO_DATA, p);   // D0-D7 now belong to pio0
    dma_a = dma_claim_unused_channel(true);
    dma_b = dma_claim_unused_channel(true);
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
}

static void bus_pio_stop(void) {
    pio_sm_set_enabled(BUS_PIO_ADDR, SM_ADDR, false);
    pio_sm_set_enabled(BUS_PIO_DATA, SM_DATA, false);
    pio_sm_set_enabled(BUS_PIO_DATA, SM_OE, false);
    dma_stop(dma_a);                           // both first, then abort: they chain to each other
    dma_stop(dma_b);
    pio_sm_set_pindirs_with_mask(BUS_PIO_DATA, SM_OE, 0, 0xffu << PIN_D0);       // release D0-D7
}

static void bus_pio_start(const uint8_t *hi_bank) {
    bus_pio_stop();
    PIO pa = BUS_PIO_ADDR, pd = BUS_PIO_DATA;

    pio_sm_config c = gb_addr_program_get_default_config(off_addr);
    sm_config_set_in_pins(&c, 0);
    sm_config_set_jmp_pin(&c, 14);
    sm_config_set_in_shift(&c, false, false, 32);           // shift left, no autopush
    sm_config_set_mov_status(&c, STATUS_RX_LESSTHAN, 1);    // mov status: all ones when RX is empty
    pio_sm_init(pa, SM_ADDR, off_addr, &c);
    pio_sm_put(pa, SM_ADDR, (uint32_t)hi_bank >> 14);        // X = switchable bank base
    pio_sm_exec(pa, SM_ADDR, pio_encode_pull(false, true));
    pio_sm_exec(pa, SM_ADDR, pio_encode_mov(pio_x, pio_osr));
    pio_sm_exec(pa, SM_ADDR, pio_encode_jmp(off_addr));

    c = gb_data_program_get_default_config(off_data);
    sm_config_set_out_pins(&c, PIN_D0, 8);
    sm_config_set_out_shift(&c, true, false, 32);
    pio_sm_init(pd, SM_DATA, off_data, &c);

    c = gb_oe_program_get_default_config(off_oe);
    sm_config_set_in_pins(&c, 13);
    sm_config_set_in_pin_count(&c, 14);
    sm_config_set_out_pins(&c, PIN_D0, 8);
    sm_config_set_out_shift(&c, true, false, 32);           // OSR shifts right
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
    dma_channel_configure(dma_b, &cb, &pd->txf[SM_DATA], img, 1, false);

    pio_sm_set_enabled(pd, SM_DATA, true);
    pio_sm_set_enabled(pd, SM_OE, true);
    dma_channel_start(dma_a);
    pio_sm_set_enabled(pa, SM_ADDR, true);
}

static void __not_in_flash_func(copy_words)(void *dst, const void *src, uint32_t bytes) {   // RAM-resident
    uint32_t *d = dst;
    const uint32_t *s = src;
    for (uint32_t i = 0; i < bytes / 4; i++) d[i] = s[i];
}

// Core 1: writes and registers only; reads are served by PIO + DMA. Runs from RAM, no interrupts (FW-B1).
// Writes are latched on the rising edge of /WR from the last sample taken while /WR was low (FW-B4).
// MIDI registers (regs ROMs): bytes 7FF0-7FFF of bank 1 in the RAM copy of the ROM are kept current here;
// 7FF0 holds the next FIFO byte (FD when empty), popped when a read of 7FF0 ends.
static void __not_in_flash_func(bus_engine)(void) {
    const uint32_t RD = 1u << PIN_RD, WR = 1u << PIN_WR;
    const cart_t c = cart;
    const uint32_t bmask = c.banks - 1;
    uint32_t bank1 = 1, bank2 = 0, mode = 0, lo_bank = 0, hi_bank = 1 & bmask, rambank = 0;
    bool ram_en = false;
    uint8_t *regs = c.regs ? (uint8_t *)c.rom + (1 & bmask) * 0x4000 + 0x3ff0 : NULL;
    uint32_t last = 0;
    bool wr = false, in_pop = false, staged = false, first = true;
    uint32_t cur_a = 0xffffffff, cur_n = 0, tn = 0;   // read trace
    uint32_t ovf_seen = 0;

    while (true) {
        uint32_t s = sio_hw->gpio_in;
        uint32_t a = s & 0xffff;
        bool rd = (s & (RD | WR)) == WR;
        if (in_pop && !(rd && a == 0x7ff0)) {          // the 7FF0 read ended: pop what it returned
            in_pop = false;
            if (staged) { mfifo_tail = mfifo_tail + 1; mfifo_popped++; staged = false; }
        }
        if (!(s & WR)) { last = s; wr = true; continue; }
        if (wr) {                                      // /WR just rose: commit the write
            wr = false;
            uint32_t wa = last & 0xffff, d = (last >> PIN_D0) & 0xff;
            if ((wa & 0xe000) == 0xa000) {
                if (ram_en) { img[wa] = d; sram_writes++; }
                continue;
            }
            if (wa & 0x8000 || !c.mbc1) continue;
            switch (wa >> 13) {
            case 0: ram_en = c.ram_size && (d & 0x0f) == 0x0a; break;
            case 1: bank1 = d & 0x1f; if (!bank1) bank1 = 1; break;
            case 2: bank2 = d & 0x03; break;
            case 3: mode = d & 0x01; break;
            }
            uint32_t h = ((bank2 << 5) | bank1) & bmask;
            if (h != hi_bank) {                        // instant: gb_addr reloads X every pass
                hi_bank = h;
                BUS_PIO_ADDR->txf[SM_ADDR] = (uint32_t)(c.rom + h * 0x4000) >> 14;
            }
            uint32_t l = mode ? (bank2 << 5) & bmask : 0;
            if (l != lo_bank) {                        // MBC1 mode 1 on big ROMs only: a 16 KB copy (~20 us)
                lo_bank = l;
                copy_words(img, c.rom + l * 0x4000, 0x4000);
            }
            uint32_t r = mode && c.ram_size > 8192 ? bank2 : 0;
            if (r != rambank) {                        // RAM banking: swap the 8 KB window (~40 us)
                copy_words(sram + rambank * 0x2000, img + 0xa000, 0x2000);
                copy_words(img + 0xa000, sram + r * 0x2000, 0x2000);
                rambank = r;
                cur_rambank = r;
            }
            continue;
        }
        if (rd && !(a & 0x8000)) {
            if (first) { first = false; first_rd_t = timer_hw->timerawl; first_rd_a = a; }
            if (a != cur_a) {
                if (cur_a != 0xffffffff && tn < TRACE_N) { trace[tn++] = cur_a | (cur_n < 0xffff ? cur_n : 0xffff) << 16; trace_n = tn; }
                cur_a = a;
                cur_n = 0;
            }
            cur_n++;
            if (regs && a == 0x7ff0) in_pop = true;
            if (regs && a == 0x7ff3) mfifo_ovf_ack = ovf_seen;
        }
        if (regs && !in_pop) {                         // keep the register bytes current between reads
            uint32_t t = mfifo_tail, hd = mfifo_head;
            if (!staged) {
                if (hd != t) { regs[0] = mfifo[t & (MFIFO_N - 1)]; staged = true; }
                else regs[0] = 0xfd;
            }
            uint32_t n = hd - t;
            regs[1] = n > 0xff ? 0xff : n;
            ovf_seen = mfifo_ovf;
            regs[3] = if_flags | (ovf_seen != mfifo_ovf_ack ? 0x80 : 0);
        }
    }
}

// ---------------------------------------------------------------- power log
// Kept in RAM while the module stays powered: run on cart power, then plug USB in (without switching the
// Game Boy off) and press l to see what happened.

typedef struct { uint32_t ms; char what; uint16_t mv, min_mv; } plog_t;
#define PLOG_N 32
static plog_t plog[PLOG_N];
static uint32_t plog_n, boot_reason;
static uint16_t vcc_min_mv = 0xffff;           // lowest cart VCC since the last logged event

static void plog_add(char what, float v) {
    plog[plog_n % PLOG_N] = (plog_t){to_ms_since_boot(get_absolute_time()), what, (uint16_t)(v * 1000),
                                     vcc_min_mv};
    plog_n++;
    vcc_min_mv = 0xffff;
}

static void plog_print(void) {
    static const struct { uint32_t bit; const char *name; } R[] = {
        {POWMAN_CHIP_RESET_HAD_POR_BITS, "power-on"}, {POWMAN_CHIP_RESET_HAD_BOR_BITS, "BROWN-OUT"},
        {POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS, "RUN pin"}, {POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS, "debug"},
        {POWMAN_CHIP_RESET_HAD_RESCUE_BITS, "rescue"}, {POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS, "GLITCH"},
        {POWMAN_CHIP_RESET_HAD_SWCORE_PD_BITS, "switched-core power-down"},
        {POWMAN_CHIP_RESET_HAD_HZD_SYS_RESET_REQ_BITS, "software"},
        {POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_SWCORE_BITS | POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_BITS |
         POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_ASYNC_BITS | POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_PSM_BITS,
         "watchdog"}};
    printf("module up %lu ms, last reset:", (unsigned long)to_ms_since_boot(get_absolute_time()));
    for (unsigned i = 0; i < sizeof R / sizeof R[0]; i++)
        if (boot_reason & R[i].bit) printf(" %s", R[i].name);
    printf(" (chip_reset %08lx)\n", (unsigned long)boot_reason);
    diag_print();
    uint32_t first = plog_n > PLOG_N ? plog_n - PLOG_N : 0;
    if (plog_n > PLOG_N) printf("(%lu older events dropped)\n", (unsigned long)first);
    for (uint32_t i = first; i < plog_n; i++) {
        const plog_t *e = &plog[i % PLOG_N];
        printf("%8lu ms  %-10s %.2f V  (min since previous %.2f V)\n", (unsigned long)e->ms,
               e->what == 'U' ? "VCC up" : e->what == 'D' ? "VCC DOWN" : "start", e->mv / 1000.0f,
               e->min_mv == 0xffff ? 0.0f : e->min_mv / 1000.0f);
    }
    printf("lowest cart VCC since then: %.2f V\n", vcc_min_mv == 0xffff ? 0.0f : vcc_min_mv / 1000.0f);
    if (first_rd_t)
        printf("first ROM read: %+ld us from the last start, address %04lx\n",
               (long)(int32_t)(first_rd_t - start_t), (unsigned long)first_rd_a);
    else
        printf("first ROM read: none since the engine was loaded\n");
}

// ---------------------------------------------------------------- helpers

static float cart_vcc(void) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    float v = (sum / 16.0f) * 3.3f / 4095.0f * 2.0f;
    uint16_t mv = (uint16_t)(v * 1000);
    if (v > 1.0f && mv < vcc_min_mv) vcc_min_mv = mv;
    return v;
}

static void set_hold(bool on) {
    hold = on;
    gpio_put(PIN_RSTHOLD, on);
}

// The engine is (re)loaded with a fresh mapper whenever the cart stops, so a start only has to raise OE and
// release reset (FW-R5 order). A start is then a few microseconds after cart VCC is first seen.
static bool engine_ok;

static void engine_load(void) {
    const char *err = cart_load(&ROMS[rom_sel]);
    engine_ok = !err;
    if (err) { printf("can't serve %s: %s\n", ROMS[rom_sel].name, err); return; }
    multicore_reset_core1();
    if (img_loaded) copy_words(sram + cur_rambank * 0x2000, img + 0xa000, 0x2000);   // keep the save
    copy_words(img, cart.rom, 0x4000);
    copy_words(img + 0xa000, sram, 0x2000);
    cur_rambank = 0;
    img_loaded = true;
    const uint8_t *hi = cart.rom + (1 & (cart.banks - 1)) * 0x4000;
    if (cart.regs) {                           // register bytes 7FF0-7FFF in bank 1 (FF filler in mGB)
        uint8_t *r = (uint8_t *)hi + 0x3ff0;
        r[0] = 0xfd; r[1] = 0; r[2] = 0x01; r[3] = 0;
        for (int k = 4; k < 16; k++) r[k] = 0xff;
    }
    first_rd_t = 0;
    trace_n = 0;
    bus_pio_start(hi);
    multicore_launch_core1(bus_engine);
}

static bool cart_start(void) {
    if (!engine_ok) return false;
    start_t = timer_hw->timerawl;
    gpio_put(PIN_OE, 1);
    sleep_us(5);
    set_hold(false);
    return true;
}

static void cart_stop(void) {
    set_hold(true);
    gpio_put(PIN_OE, 0);
    engine_load();
}

static void status(void) {
    uint ver = rp2350_rom_version();   // 2 = A2, 3 = A3, 4 = A4 (chip_version reads 3 for both A3 and A4)
    bool qfn60 = sysinfo_hw->package_sel & 1;
    float v = cart_vcc();
    printf("\nmGB bring-up | RP2350%s stepping A%u | %lu MHz\n", qfn60 ? "A (QFN-60?!)" : "B", ver,
           (unsigned long)(clock_get_hz(clk_sys) / 1000000));
    printf("cart VCC   %.2f V  (%s)\n", v, v > VCC_ON ? "valid" : v < 1.0f ? "absent" : "LOW");
    printf("mode       %s\n", rom_mode ? "ROM" : "passive: data bus never driven");
    printf("bus        PIO + DMA, address sampled when the DMA is ready (no queue), RX stalls %s\n",
           BUS_PIO_ADDR->fdebug & (1u << (PIO_FDEBUG_RXSTALL_LSB + SM_ADDR)) ? "YES (should not happen)" : "none");
    printf("ROM        %s (%u KB)%s   save RAM writes %lu\n", ROMS[rom_sel].name,
           (unsigned)((ROMS[rom_sel].end - ROMS[rom_sel].data) / 1024),
           cart.rom && cart.rom != ROMS[rom_sel].data ? " [selected, not yet running: press r]" : "",
           (unsigned long)sram_writes);
    printf("/RST sense %s     reset hold %s     OE %s\n", gpio_get(PIN_RST) ? "high" : "low ",
           hold ? "ON " : "off", gpio_get(PIN_OE) ? "high" : "low");
    vin_status();
    usb_audio_status();
    printf("MIDI in    USB %lu  DIN %lu bytes (active sense %lu, SysEx %lu dropped, clock %lu)  USB %s\n",
           (unsigned long)usb_bytes, (unsigned long)din_bytes, (unsigned long)midi_sense,
           (unsigned long)midi_sysex, (unsigned long)midi_clock,
           tud_mounted() ? "mounted" : "not mounted");
    printf("MIDI FIFO  %lu queued, %lu popped by the Game Boy, %lu overflows   registers %s\n",
           (unsigned long)(mfifo_head - mfifo_tail), (unsigned long)mfifo_popped, (unsigned long)mfifo_ovf,
           cart.regs ? "on (7FF0-7FFF)" : "off");
}

static void help(void) {
    printf("keys: s status, g bus snapshot, w bus watch (500 ms), b ROM/passive mode, o next ROM, r reset, "
           "t VIN test tone, v VIN waveform, a USB audio AGC, m MIDI monitor, l power log, x read trace, h help\n");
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

// ---------------------------------------------------------------- VIN audio
// PWM on GPIO34: 8-bit, 200 MHz / 256 = 781 kHz carrier (FW-A1), samples from a ~32 kHz timer on core 0
// (a timer for now, not DMA). Idle = 50% duty, which the cart's AC-coupling cap turns into silence.
// Sources: the 440 Hz test tone ('t'), or a mono synth played by MIDI channel 6 (mGB uses channels 1-5):
// last-note priority, velocity sets the level, pitch bend +-2 semitones. 'v' picks the waveform.
// The Game Boy only mixes VIN in if NR50 bits 7/3 are set: use the "mGB + VIN" ROM, and close JP1.

#include <math.h>

#define VIN_CH        5                        // MIDI channel 6 (0-based)
#define SAMPLE_US     31                       // ~32.26 kHz

static const uint8_t sine64[64] = {
    128, 140, 153, 165, 177, 188, 199, 209, 218, 226, 234, 240, 245, 250, 253, 254,
    255, 254, 253, 250, 245, 240, 234, 226, 218, 209, 199, 188, 177, 165, 153, 140,
    128, 116, 103,  91,  79,  68,  57,  47,  38,  30,  22,  16,  11,   6,   3,   2,
      1,   2,   3,   6,  11,  16,  22,  30,  38,  47,  57,  68,  79,  91, 103, 116};
static const char *const WAVES[] = {"sine", "square", "saw", "triangle", "supersaw", "FM", "PWM"};
#define NWAVES (sizeof WAVES / sizeof WAVES[0])
static int8_t sine256[256];                    // -127 .. 127, filled in tone_init
static uint32_t phase2, phase3, lfo;           // supersaw voices, LFO for FM depth and PWM width
#define LFO_INC ((uint32_t)(0.25 * 4294967296.0 * SAMPLE_US / 1e6))   // 0.25 Hz
static volatile uint32_t phase_inc, vin_amp;   // vin_amp: 0 (silent) .. 127
static volatile uint8_t vin_wave;
static uint32_t phase;
static struct repeating_timer tone_timer;
static uint8_t vin_note, vin_vel;              // sounding MIDI note (0 = none)
static int16_t vin_bend;                       // -8192 .. 8191

// Streamed audio (console 'p'): unsigned 8-bit mono at the sample rate, from firmware/tools/play_audio.py.
#define AUD_N 16384                            // ~0.5 s
static uint8_t aud[AUD_N];
static volatile uint32_t aud_head, aud_tail;   // free-running; both sides on core 0 (main loop, timer IRQ)
static volatile bool aud_play;
static volatile uint32_t aud_underruns;

static bool tone_tick(struct repeating_timer *t) {
    (void)t;
    if (usb_audio_active()) return true;       // the USB audio DMA owns the PWM
    if (aud_play) {
        uint32_t tl = aud_tail;
        if (tl != aud_head) {
            pwm_set_gpio_level(PIN_VINPWM, aud[tl & (AUD_N - 1)]);
            aud_tail = tl + 1;
        } else {
            aud_underruns++;
        }
        return true;
    }
    phase += phase_inc;
    int32_t x;                                 // -127 .. 127
    switch (vin_wave) {
    case 0: x = (int32_t)sine64[phase >> 26] - 128; break;
    case 1: x = phase < 0x80000000u ? 127 : -127; break;
    case 2: x = (int32_t)(phase >> 24) - 128; break;
    case 3: { int32_t r = phase >> 23; x = (r < 256 ? r : 511 - r) - 128; break; }  // triangle
    case 4: {                                  // supersaw: three saws, +-0.7% detune
        uint32_t d = phase_inc / 143;
        phase2 += phase_inc + d;
        phase3 += phase_inc - d;
        x = ((int32_t)(phase >> 24) + (int32_t)(phase2 >> 24) + (int32_t)(phase3 >> 24) - 384) / 3;
        break;
    }
    case 5: {                                  // 2-op FM, modulator at 2x, index 0.5 .. 3.5 swept by the LFO
        lfo += LFO_INC;
        int32_t index16 = 2 * 65536 + sine256[lfo >> 24] * (int32_t)(1.5 * 65536 / 127);   // 16.16
        int32_t m = sine256[(phase << 1) >> 24];                    // modulator, -127 .. 127
        // phase offset = index * (m / 127) * 2^32 / (2 pi), index = index16 / 65536; 2^32 / (2 pi 127) = 5382404
        uint32_t off = (uint32_t)(((int64_t)m * index16 * 5382404) >> 16);
        x = sine256[(phase + off) >> 24];
        break;
    }
    default: {                                 // PWM: duty 10% .. 90% swept by the LFO
        lfo += LFO_INC;
        uint32_t width = 0x80000000u + (uint32_t)((int32_t)sine256[lfo >> 24] * (int32_t)(0x66666666 / 127));
        x = phase < width ? 127 : -127;
        break;
    }
    }
    pwm_set_gpio_level(PIN_VINPWM, (uint16_t)(128 + x * (int32_t)vin_amp / 127));
    return true;
}

static void vin_freq(float hz) {
    phase_inc = (uint32_t)(hz * 4294967296.0f * SAMPLE_US / 1e6f);
}

static void vin_update(void) {                 // after a note, velocity, bend or tone change
    if (tone_on) { vin_freq(440.0f); vin_amp = 127; return; }
    if (!vin_note) { vin_amp = 0; return; }
    vin_freq(440.0f * powf(2.0f, (vin_note - 69 + vin_bend * (2.0f / 8192.0f)) / 12.0f));
    vin_amp = vin_vel;
}

// Complete channel-voice messages, from the merged MIDI stream (running status handled here).
static void vin_midi(uint8_t st, uint8_t d1, uint8_t d2) {
    if ((st & 0x0f) != VIN_CH) return;
    switch (st & 0xf0) {
    case 0x90: if (d2) { vin_note = d1; vin_vel = d2; break; }   // fall through: velocity 0 = note off
    /* fallthrough */
    case 0x80: if (d1 == vin_note) vin_note = 0; break;
    case 0xe0: vin_bend = (int16_t)((d2 << 7 | d1) - 8192); break;
    case 0xb0: if (d1 == 123) vin_note = 0; break;              // all notes off
    default: return;
    }
    vin_update();
}

static void vin_parse(uint8_t b) {
    static uint8_t st, d[2], n;
    if (b >= 0xf8) return;                     // real-time: no effect on running status
    if (b & 0x80) { st = b < 0xf0 ? b : 0; n = 0; return; }
    if (!st) return;
    d[n++] = b;
    uint8_t need = ((st & 0xe0) == 0xc0) ? 1 : 2;               // Cx, Dx take one data byte
    if (n >= need) { vin_midi(st, d[0], need > 1 ? d[1] : 0); n = 0; }
}

// Stream state machine, run from the main loop. Protocol: 'p', 4-byte little-endian length, then the samples.
// Reads only as much as the ring has room for, so USB flow control paces the host.
static bool aud_stream;
static uint32_t aud_left, aud_last_ms;

static void aud_start(void) {
    uint8_t h[4];
    for (int i = 0; i < 4; i++) {
        int c = getchar_timeout_us(200000);
        if (c < 0) { printf("audio: no length\n"); return; }
        h[i] = (uint8_t)c;
    }
    aud_left = h[0] | h[1] << 8 | h[2] << 16 | (uint32_t)h[3] << 24;
    aud_head = aud_tail = 0;
    aud_underruns = 0;
    aud_play = false;
    aud_stream = true;
    aud_last_ms = to_ms_since_boot(get_absolute_time());
    printf("audio: receiving %lu samples (%.1f s)\n", (unsigned long)aud_left, aud_left * SAMPLE_US / 1e6f);
}

static void aud_poll(uint32_t now) {
    while (aud_left) {
        uint32_t space = AUD_N - (aud_head - aud_tail);
        uint32_t avail = tud_cdc_available();
        if (!space || !avail) break;
        uint32_t idx = aud_head & (AUD_N - 1);
        uint32_t n = AUD_N - idx;              // up to the end of the ring
        if (n > space) n = space;
        if (n > avail) n = avail;
        if (n > aud_left) n = aud_left;
        n = tud_cdc_read(&aud[idx], n);
        if (!n) break;
        aud_head += n;
        aud_left -= n;
        aud_last_ms = now;
    }
    if (!aud_play && (aud_head - aud_tail >= AUD_N / 2 || !aud_left)) aud_play = true;   // half-full pre-buffer
    bool done = !aud_left && aud_head == aud_tail;
    bool stalled = aud_left && now - aud_last_ms > 1000;
    if (done || stalled) {
        aud_play = false;
        aud_stream = false;
        printf("audio: %s, %lu underruns\n", done ? "done" : "stream stalled, stopped",
               (unsigned long)aud_underruns);
    }
}

static void vin_status(void) {
    printf("VIN        %s, %s wave, ch 6 note %u   MIDI monitor %s\n", tone_on ? "440 Hz test tone" : "MIDI ch 6",
           WAVES[vin_wave], vin_note, midi_mon ? "on" : "off");
}

static void tone_init(void) {
    for (int i = 0; i < 256; i++) sine256[i] = (int8_t)lrintf(127.0f * sinf(i * 6.2831853f / 256.0f));
    gpio_set_function(PIN_VINPWM, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(PIN_VINPWM);
    pwm_config c = pwm_get_default_config();
    pwm_config_set_wrap(&c, 255);
    pwm_init(slice, &c, true);
    pwm_set_gpio_level(PIN_VINPWM, 128);
    add_repeating_timer_us(-SAMPLE_US, tone_tick, NULL, &tone_timer);
}

// ---------------------------------------------------------------- MIDI

// One byte from either input: into the FIFO and the monitor. Active sensing is dropped (FW-D1), and so is
// SysEx (F0 ... F7): mGB ignores F0 but would run the SysEx data bytes through the last channel status as
// notes or CCs, and macOS sends a MIDI-CI discovery SysEx whenever the port opens. Real-time bytes inside a
// SysEx still pass. Each input keeps its own SysEx state.
static void midi_in(uint8_t b, char src) {
    static int col;
    static char last_src;
    static bool sx_usb, sx_din;
    bool *sx = src == 'U' ? &sx_usb : &sx_din;
    if (b == 0xfe) { midi_sense++; return; }
    if (b < 0xf8) {                         // not real-time
        if (b == 0xf0) *sx = true;
        else if (b & 0x80 && b != 0xf7) *sx = false;   // any other status ends it
        if (*sx || b == 0xf7) {
            if (b == 0xf7) *sx = false;
            midi_sysex++;
            return;
        }
    }
    mfifo_push(b);
    vin_parse(b);
    if (b == 0xf8) { midi_clock++; return; }
    if (!midi_mon) return;
    if (b & 0x80 || col >= 16 || src != last_src) {
        printf("\nMIDI %s:", src == 'U' ? "USB" : "DIN");
        col = 0;
        last_src = src;
    }
    printf(" %02x", b);
    col++;
}

static void midi_poll(void) {
    while (uart_is_readable(uart0)) {
        din_bytes++;
        din_last_ms = to_ms_since_boot(get_absolute_time());
        midi_in(uart_getc(uart0), 'D');
    }
    uint8_t buf[64];
    uint32_t n;
    while (tud_midi_available() && (n = tud_midi_stream_read(buf, sizeof buf)) > 0) {
        usb_bytes += n;
        for (uint32_t i = 0; i < n; i++) midi_in(buf[i], 'U');
    }
    uint32_t now = to_ms_since_boot(get_absolute_time());
    if_flags = (tud_mounted() ? 0x01 : 0) | (din_bytes && now - din_last_ms < 1000 ? 0x02 : 0);
}

// Opening the console at 1200 baud reboots into BOOTSEL (stdio_usb's version is off when the app owns TinyUSB).
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *lc) {
    (void)itf;
    if (lc->bit_rate == 1200) reset_usb_boot(0, 0);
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

    gpio_set_function(PIN_MIDI_RX, GPIO_FUNC_UART);   // uart_init runs in main, after the clock change
}

// ---------------------------------------------------------------- crash / hang diagnostics
// Watchdog scratch registers survive the reboot: [4] magic, [5] main-loop stage, [6] fault PC, [7] fault LR.
#define DIAG_MAGIC 0xd1a90001u
#define CRUMB(n) (watchdog_hw->scratch[5] = (n))
static const char *const STAGES[] = {"?", "tud_task", "usb_audio_task", "cart VCC", "midi_poll", "audio stream",
                                     "console command", "status/print"};
static uint32_t diag_kind, diag_stage, diag_pc, diag_lr;   // what the last reboot recorded

void __attribute__((used)) hardfault_c(uint32_t *frame) {
    watchdog_hw->scratch[4] = DIAG_MAGIC;
    watchdog_hw->scratch[6] = frame[6];        // stacked PC
    watchdog_hw->scratch[7] = frame[5];        // stacked LR
    watchdog_reboot(0, 0, 0);
    while (true) tight_loop_contents();
}

void __attribute__((naked)) isr_hardfault(void) {
    __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n b hardfault_c\n");
}

static void diag_boot(void) {
    if (watchdog_caused_reboot() || watchdog_hw->scratch[4] == DIAG_MAGIC) {
        diag_kind = watchdog_hw->scratch[4] == DIAG_MAGIC ? 2 : 1;   // 2 = fault, 1 = hang (watchdog)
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

int main(void) {
    pins_init();                            // before stdio: the bus must be safe immediately
    boot_reason = powman_hw->chip_reset;
    diag_boot();
    vreg_set_voltage(SYS_VREG);
    sleep_ms(2);
    set_sys_clock_khz(SYS_CLOCK_KHZ, true);
    uart_init(uart0, 31250);                // re-derive the MIDI baud rate from the new clk_peri
    tusb_init();                            // composite CDC + MIDI; stdio_usb uses the CDC interface
    stdio_init_all();
    tone_init();
    usb_audio_init(PIN_VINPWM);
    bus_pio_init();
    settings_load();
    engine_load();                          // ready with OE low, so the first start is immediate

    watchdog_enable(3000, true);              // reboots (and records the stage) if the main loop hangs
    bool was_connected = false;
    uint32_t last_vcc = 0, last_led = 0, vcc_count = 0;
    while (true) {
        uint32_t now = to_ms_since_boot(get_absolute_time());
        watchdog_update();
        CRUMB(1);
        tud_task();
        CRUMB(2);
        usb_audio_task();
        CRUMB(3);

        bool conn = stdio_usb_connected();
        if (conn && !was_connected) {
            sleep_ms(50);
            status();
            plog_print();
            help();
        }
        was_connected = conn;

        if (!cart_power) {                      // every pass: start as soon as cart VCC is there
            float v = cart_vcc();
            if (v > VCC_ON) {
                bool started = rom_mode && cart_start();     // before anything that can block
                cart_power = true;
                vcc_count = 0;
                plog_add('U', v);
                if (started) plog_add('S', v);
                printf("\ncart VCC up: %.2f V\n", v);
                if (started) printf("serving %s, reset released\n", ROMS[rom_sel].name);
            }
        } else if (now != last_vcc) {           // every 1 ms, debounced
            last_vcc = now;
            float v = cart_vcc();
            vcc_count = v < VCC_OFF ? vcc_count + 1 : 0;
            if (vcc_count >= VCC_OFF_MS) {
                cart_power = false;
                vcc_count = 0;
                cart_stop();
                plog_add('D', v);
                printf("\ncart VCC down: %.2f V\n", v);
            }
        }

        if (now - last_led >= (cart_power ? 100u : 500u)) {
            last_led = now;
            gpio_xor_mask64(1ull << PIN_LED);
        }

        CRUMB(4);
        midi_poll();

        CRUMB(5);
        if (aud_stream) { aud_poll(now); continue; }   // the console input is audio data
        CRUMB(6);
        int c = getchar_timeout_us(0);
        switch (c) {
        case 's': status(); break;
        case 'l': plog_print(); break;
        case 'a': usb_audio_toggle_agc(); break;
        case 'x': {
            uint32_t n = trace_n;
            printf("read trace: %lu reads (address:samples=byte), ~0.1 us per sample\n", (unsigned long)n);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t a = trace[i] & 0xffff, k = trace[i] >> 16;
                printf("%04lx:%-3lu=%02x%s", (unsigned long)a, (unsigned long)k,
                       a < 0x4000 && cart.rom ? cart.rom[a] : 0, i % 8 == 7 ? "\n" : "  ");
            }
            printf("\n");
            break;
        }
        case 'p': aud_start(); break;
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
                cart_stop();
                sleep_ms(200);
                if (cart_start()) printf("Game Boy reset: %s\n", ROMS[rom_sel].name);
            } else {
                set_hold(!hold);
                printf("reset hold %s\n", hold ? "ON" : "off (Game Boy running, no ROM served)");
            }
            break;
        case 'o':
            rom_sel = (rom_sel + 1) % NROMS;
            settings_save();
            printf("ROM: %s (saved; press r, or power-cycle / restart the cart, to run it)\n", ROMS[rom_sel].name);
            break;
        case 't': tone_on = !tone_on; vin_update(); printf("VIN test tone %s\n", tone_on ? "440 Hz" : "off"); break;
        case 'v':
            vin_wave = (vin_wave + 1) % NWAVES;
            printf("VIN waveform: %s\n", WAVES[vin_wave]);
            break;
        case 'm': midi_mon = !midi_mon; printf("MIDI monitor %s\n", midi_mon ? "on" : "off"); break;
        case 'h': case '?': help(); break;
        default: break;
        }
    }
}
