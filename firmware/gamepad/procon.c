// Wired Switch Pro Controller protocol (HID), as documented by dekuNukem/Nintendo_Switch_Reverse_Engineering.
//
// Host -> controller (output reports, interrupt OUT or SET_REPORT):
//   80 01  status       -> 81 01 00 03 <MAC, little-endian>
//   80 02  handshake    -> 81 02
//   80 03  3 Mbit/s     -> 81 03
//   80 04  USB only, no timeout: start the 0x30 input reports
//   80 05  back to Bluetooth: stop them
//   01 <counter> <8 bytes rumble> <subcommand> <args>  -> 21 <input report> <ack> <subcommand> <reply>
//   10 <counter> <8 bytes rumble>                      (rumble only: ignored, there is no motor)
// Controller -> host: 30 <timer> <battery/connection> <buttons x3> <left stick x3> <right stick x3> <vibrator>
// <IMU, 3 x 12 bytes>, every 8 ms while streaming.
//
// Subcommand 10 (SPI flash read) serves the parts of the controller's flash a host reads: device type, colors,
// and the factory stick / IMU calibration, from a small image built here (sticks centred at 0x800 with a range
// of 0x700, so the reports below use the full range). Everything else is acknowledged and ignored.

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "tusb.h"
#include "procon.h"

#define REPORT_LEN 64
#define QUEUE_N 8
#define INPUT_PERIOD_US 8000
#define AUTOSTART_MS 2000                    // no handshake from the host by then: stream anyway

static uint8_t mac[6];
static uint8_t spi_6000[0x100], spi_8000[0x40];

static volatile uint32_t buttons;
static volatile uint16_t stick_lx = PC_STICK_CENTER, stick_ly = PC_STICK_CENTER;

static uint8_t queue[QUEUE_N][REPORT_LEN];
static uint32_t q_head, q_tail;              // free-running
static bool streaming, handshaken;
static uint8_t timer;
static uint32_t last_input_us, mounted_ms;
static uint32_t n_cmds, n_subcmds, n_inputs, n_dropped, n_unknown;
static uint8_t last_sub[8];                  // recent subcommands, for the console
static uint32_t n_last_sub;

static void pack12(uint8_t *p, uint16_t a, uint16_t b) {
    p[0] = (uint8_t)(a & 0xff);
    p[1] = (uint8_t)(((a >> 8) & 0x0f) | ((b & 0x0f) << 4));
    p[2] = (uint8_t)(b >> 4);
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

void procon_init(void) {
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    for (int i = 0; i < 6; i++) mac[i] = id.id[i + 2];
    mac[0] = (mac[0] & 0xfe) | 0x02;         // locally administered, unicast

    memset(spi_6000, 0xff, sizeof spi_6000);
    memset(spi_8000, 0xff, sizeof spi_8000);  // 0x8010 / 0x8026: no user calibration
    spi_6000[0x12] = 0x03;                   // device type: Pro Controller
    spi_6000[0x13] = 0xa0;
    spi_6000[0x1b] = 0x01;                   // colors present
    uint8_t *imu = spi_6000 + 0x20;          // factory IMU calibration: origins 0, unit sensitivities
    for (int i = 0; i < 3; i++) {
        put16(imu + 0 + 2 * i, 0);
        put16(imu + 6 + 2 * i, 0x4000);
        put16(imu + 12 + 2 * i, 0);
        put16(imu + 18 + 2 * i, 0x343b);
    }
    uint8_t *ls = spi_6000 + 0x3d;           // left stick: above-centre range, centre, below-centre range
    pack12(ls + 0, PC_STICK_RANGE, PC_STICK_RANGE);
    pack12(ls + 3, PC_STICK_CENTER, PC_STICK_CENTER);
    pack12(ls + 6, PC_STICK_RANGE, PC_STICK_RANGE);
    uint8_t *rs = spi_6000 + 0x46;           // right stick: centre, below, above
    pack12(rs + 0, PC_STICK_CENTER, PC_STICK_CENTER);
    pack12(rs + 3, PC_STICK_RANGE, PC_STICK_RANGE);
    pack12(rs + 6, PC_STICK_RANGE, PC_STICK_RANGE);
    static const uint8_t colors[12] = {0xc4, 0xc0, 0xbd,    // body: DMG grey
                                       0x9a, 0x22, 0x57,    // buttons: DMG A/B magenta
                                       0xc4, 0xc0, 0xbd,    // grips
                                       0xc4, 0xc0, 0xbd};
    memcpy(spi_6000 + 0x50, colors, sizeof colors);
    static const uint8_t params[6 + 18 + 18] = {   // 6-axis offsets, then left / right stick dead zone + range
        0x50, 0xfd, 0x00, 0x00, 0xc6, 0x0f,
        0x0f, 0x30, 0x61, 0x96, 0x30, 0xf3, 0xd4, 0x14, 0x54, 0x41, 0x15, 0x54, 0xc7, 0x79, 0x9c, 0x33, 0x36, 0x63,
        0x0f, 0x30, 0x61, 0x96, 0x30, 0xf3, 0xd4, 0x14, 0x54, 0x41, 0x15, 0x54, 0xc7, 0x79, 0x9c, 0x33, 0x36, 0x63,
    };
    memcpy(spi_6000 + 0x80, params, sizeof params);
}

void procon_set(uint32_t b, uint16_t lx, uint16_t ly) {
    buttons = b;
    stick_lx = lx;
    stick_ly = ly;
}

bool procon_streaming(void) {
    return streaming;
}

static uint8_t *enqueue(void) {
    if (q_head - q_tail >= QUEUE_N) {
        n_dropped++;
        return NULL;
    }
    uint8_t *r = queue[q_head++ % QUEUE_N];
    memset(r, 0, REPORT_LEN);
    return r;
}

// bytes 1-12 of an input report: timer, battery, buttons, sticks, vibrator
static void input_part(uint8_t *r) {
    uint32_t b = buttons;
    r[1] = timer++;
    r[2] = 0x91;                             // battery full, charging; Pro Controller, USB powered
    r[3] = (uint8_t)b;
    r[4] = (uint8_t)(b >> 8);
    r[5] = (uint8_t)(b >> 16);
    pack12(r + 6, stick_lx, stick_ly);
    pack12(r + 9, PC_STICK_CENTER, PC_STICK_CENTER);
    r[12] = 0x80;                            // vibrator input report: idle
}

static void reply_sub(uint8_t sub, uint8_t ack, const uint8_t *data, uint32_t len) {
    uint8_t *r = enqueue();
    if (!r) return;
    r[0] = 0x21;
    input_part(r);
    r[13] = ack;
    r[14] = sub;
    if (len > REPORT_LEN - 15) len = REPORT_LEN - 15;
    if (len) memcpy(r + 15, data, len);
}

static void spi_read(uint32_t addr, uint8_t len, uint8_t *out) {
    for (uint32_t i = 0; i < len; i++) {
        uint32_t a = addr + i;
        out[i] = a >= 0x6000 && a < 0x6100 ? spi_6000[a - 0x6000]
               : a >= 0x8000 && a < 0x8040 ? spi_8000[a - 0x8000] : 0xff;
    }
}

static void subcommand(const uint8_t *m, uint32_t len) {
    if (len < 11) return;
    uint8_t sub = m[10];
    const uint8_t *arg = m + 11;
    n_subcmds++;
    last_sub[n_last_sub++ % 8] = sub;
    switch (sub) {
    case 0x02: {                             // device info: firmware 3.72, Pro Controller, MAC (big-endian)
        uint8_t d[12] = {0x03, 0x48, 0x03, 0x02};
        memcpy(d + 4, mac, 6);
        d[10] = 0x01;
        d[11] = 0x01;                        // colors from SPI
        reply_sub(sub, 0x82, d, sizeof d);
        break;
    }
    case 0x10: {                             // SPI flash read: <address, 4 bytes LE> <length>
        if (len < 16) return;
        uint8_t d[5 + 0x1d];
        uint32_t addr = arg[0] | arg[1] << 8 | arg[2] << 16 | (uint32_t)arg[3] << 24;
        uint8_t n = arg[4] > 0x1d ? 0x1d : arg[4];
        memcpy(d, arg, 4);
        d[4] = n;
        spi_read(addr, n, d + 5);
        reply_sub(sub, 0x90, d, 5u + n);
        break;
    }
    case 0x01: { static const uint8_t d[] = {0x03}; reply_sub(sub, 0x81, d, sizeof d); break; }
    case 0x04: { uint8_t d[14] = {0}; reply_sub(sub, 0x83, d, sizeof d); break; }   // trigger button times
    case 0x21: {                             // NFC/IR MCU configuration
        static const uint8_t d[] = {0x01, 0x00, 0xff, 0x00, 0x03, 0x00, 0x05, 0x01};
        reply_sub(sub, 0xa0, d, sizeof d);
        break;
    }
    case 0x50: { static const uint8_t d[] = {0x83, 0x06}; reply_sub(sub, 0xd0, d, sizeof d); break; }   // voltage
    default:                                 // input mode, lights, IMU, vibration, shipment, ...: ack
        reply_sub(sub, 0x80, NULL, 0);
        break;
    }
}

static void usb_command(uint8_t cmd) {
    n_cmds++;
    uint8_t *r;
    switch (cmd) {
    case 0x01:
        if ((r = enqueue())) {
            r[0] = 0x81; r[1] = 0x01; r[2] = 0x00; r[3] = 0x03;
            for (int i = 0; i < 6; i++) r[4 + i] = mac[5 - i];
        }
        break;
    case 0x02:
    case 0x03:
        if ((r = enqueue())) { r[0] = 0x81; r[1] = cmd; }
        handshaken = true;
        break;
    case 0x04: streaming = true; handshaken = true; break;
    case 0x05: streaming = false; break;
    default: n_unknown++; break;
    }
}

static void output_report(const uint8_t *m, uint32_t len) {
    if (!len) return;
    switch (m[0]) {
    case 0x80: if (len > 1) usb_command(m[1]); break;
    case 0x01: subcommand(m, len); break;
    case 0x10: break;                        // rumble
    default: n_unknown++; break;
    }
}

void procon_task(void) {
    uint32_t now = time_us_32();
    if (!tud_mounted()) {
        streaming = handshaken = false;
        q_head = q_tail = 0;
        mounted_ms = 0;
        return;
    }
    uint32_t ms = to_ms_since_boot(get_absolute_time());
    if (!mounted_ms) mounted_ms = ms | 1;
    if (!streaming && !handshaken && ms - mounted_ms > AUTOSTART_MS) streaming = true;
    if (!tud_hid_ready()) return;
    if (q_head != q_tail) {
        uint8_t *r = queue[q_tail % QUEUE_N];
        if (tud_hid_report(r[0], r + 1, REPORT_LEN - 1)) q_tail++;
        return;
    }
    if (streaming && now - last_input_us >= INPUT_PERIOD_US) {
        uint8_t r[REPORT_LEN] = {0x30};
        input_part(r);
        if (tud_hid_report(0x30, r + 1, REPORT_LEN - 1)) {
            last_input_us = now;
            n_inputs++;
        }
    }
}

void procon_status(void) {
    printf("controller %s%s, %lu USB commands, %lu subcommands (last:", streaming ? "STREAMING" : "idle",
           handshaken ? "" : " (no handshake)", (unsigned long)n_cmds, (unsigned long)n_subcmds);
    uint32_t k = n_last_sub < 8 ? n_last_sub : 8;
    for (uint32_t i = n_last_sub - k; i != n_last_sub; i++) printf(" %02x", last_sub[i % 8]);
    printf("), %lu input reports, %lu dropped replies, %lu unknown, buttons %06lx\n", (unsigned long)n_inputs,
           (unsigned long)n_dropped, (unsigned long)n_unknown, (unsigned long)buttons);
}

// ---------------------------------------------------------------- TinyUSB HID callbacks

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen) {
    (void)instance; (void)report_id; (void)report_type; (void)buffer; (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize) {
    (void)instance; (void)report_type;
    if (report_id == 0) {                    // interrupt OUT: the report ID is the first byte
        output_report(buffer, bufsize);
        return;
    }
    uint8_t m[REPORT_LEN];                   // SET_REPORT: TinyUSB took the ID off
    uint32_t n = bufsize < REPORT_LEN - 1 ? bufsize : REPORT_LEN - 1;
    m[0] = report_id;
    memcpy(m + 1, buffer, n);
    output_report(m, n + 1);
}
