// USB audio output (FW-A3): a UAC2 48 kHz stereo 16-bit speaker, played on the VIN PWM (GPIO34).
//
// The wrap interrupt of a spare PWM slice (slice 11, never routed to a pin) fires at clk_sys / 4167 =
// 47996 Hz on core 0 and copies the next 8-bit level from a ring buffer into the VIN PWM compare register.
// No DMA: the DMA belongs to the cart bus. (A DMA channel here either lost ~2% of its pacing requests at low
// priority, or at high priority delayed bus reads enough to crash the game on the Analogue Pocket.) The main loop (usb_audio_task) keeps the ring ~10 ms
// ahead of the DMA with samples from TinyUSB's FIFO: L+R mixed to mono, automatic gain control (up to +24 dB,
// so quiet sources still use the whole 8-bit range), a tanh soft limiter, the host volume, then TPDF dither
// with first-order noise shaping (quantisation noise pushed up towards the 16 kHz filter). Taking exactly what the DMA consumed keeps
// TinyUSB's FIFO level tracking the rate difference, which its FIFO-count feedback sends back to the host.
//
// While the host streams (alternate setting 1) this owns the PWM; the synth / 'p' stream in main.c stand by.

#include <math.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "tusb.h"
#include "usb_audio.h"

#define RATE         48000
#define RING_N       2048                      // samples (8 KB of 32-bit levels), ~43 ms
#define RING_BITS    13                        // log2(bytes), for the DMA read ring
#define TARGET       960                       // keep ~20 ms queued ahead of playback (rides out main-loop stalls)
#define CHUNK        96                        // frames per read from TinyUSB

extern const uint8_t usb_itf_audio_streaming;

static uint32_t ring[RING_N] __attribute__((aligned(RING_N * 4)));   // full-word writes to the PWM CC register
static volatile uint32_t rpos;                 // free-running read index, advanced by the interrupt
static uint vin_slice;
#define PACE_SLICE 11                          // GPIO38/39: the LED on 39 is SIO, so this slice drives nothing
static uint pwm_pin;
static volatile bool active;                   // host has the streaming interface open
static bool running;                           // DMA running
static uint32_t wpos;                          // free-running write index
static uint32_t underruns, starved, frames_in;


// Feature unit: master (0), left (1), right (2). Volume in 1/256 dB.
static int8_t mute[3];
static int16_t volume[3];
static float gain_l = 0.5f, gain_r = 0.5f;     // host volume per channel, includes the /2 of the mono mix
static bool agc_on = true;
static float env, agc_gain = 1.0f;             // AGC envelope (peak follower) and smoothed gain
static float peak;                             // output peak since usb_audio_peak() (0..1)

#define AGC_TARGET   0.7f                      // envelope level the AGC aims for (then the soft limiter)
#define AGC_MAX      16.0f                     // +24 dB
#define AGC_FLOOR    0.003f                    // below this the source is treated as silence: gain holds
#define ENV_RELEASE  0.99996f                  // ~0.5 s release at 48 kHz (attack is instant)

#define VOL_MIN (-40 * 256)
#define VOL_MAX 0                              // the AGC does the boosting now

static void update_gain(void) {
    float m = mute[0] ? 0.0f : powf(10.0f, volume[0] / 256.0f / 20.0f);
    gain_l = mute[1] ? 0.0f : 0.5f * m * powf(10.0f, volume[1] / 256.0f / 20.0f);
    gain_r = mute[2] ? 0.0f : 0.5f * m * powf(10.0f, volume[2] / 256.0f / 20.0f);
}

static void __not_in_flash_func(pace_irq)(void) {
    pwm_hw->intr = 1u << PACE_SLICE;
    uint32_t r = rpos;
    pwm_hw->slice[vin_slice].cc = ring[r & (RING_N - 1)];   // channel A (GPIO34); B unused
    rpos = r + 1;
}

static uint32_t read_pos(void) {
    return rpos & (RING_N - 1);
}

static void start(void) {
    for (int i = 0; i < RING_N; i++) ring[i] = 128;
    rpos = 0;
    wpos = TARGET;                             // ~20 ms of silence queued
    pwm_hw->intr = 1u << PACE_SLICE;
    pwm_set_irq_enabled(PACE_SLICE, true);
    running = true;
}

static void stop(void) {
    pwm_set_irq_enabled(PACE_SLICE, false);
    pwm_set_gpio_level(pwm_pin, 128);
    running = false;
}

void usb_audio_init(uint pin) {
    pwm_pin = pin;
    vin_slice = pwm_gpio_to_slice_num(pin);
    pwm_config pc = pwm_get_default_config();  // pacing slice: wraps at clk_sys / (TOP + 1) ~ 48 kHz
    pwm_config_set_wrap(&pc, (uint16_t)(clock_get_hz(clk_sys) / RATE - 1));
    pwm_init(PACE_SLICE, &pc, true);
    irq_set_exclusive_handler(PWM_IRQ_WRAP_0, pace_irq);
    irq_set_priority(PWM_IRQ_WRAP_0, 0x40);    // above USB / the synth timer: steady sample timing
    irq_set_enabled(PWM_IRQ_WRAP_0, true);
    update_gain();
}

void usb_audio_toggle_agc(void) {
    agc_on = !agc_on;
    agc_gain = 1.0f;
    printf("USB audio AGC %s\n", agc_on ? "on" : "off");
}

float usb_audio_peak(void) {
    float p = peak;
    peak = 0.0f;
    return p > 1.0f ? 1.0f : p;
}

bool usb_audio_active(void) {
    return running;
}

void usb_audio_task(void) {
    if (active != running) {
        if (active) start(); else stop();
    }
    if (!running) return;

    uint32_t r = rpos;
    uint32_t fill = (wpos - r) & (RING_N - 1);
    if (fill > RING_N / 2) {                   // the DMA passed the writer: restart just ahead of it
        underruns++;
        wpos = r + 32;
        for (uint32_t i = r; i != wpos; i++) ring[i & (RING_N - 1)] = 128;
        fill = 32;
    }
    while (fill < TARGET) {
        uint32_t want = TARGET - fill;
        if (want > CHUNK) want = CHUNK;
        uint32_t avail = tud_audio_available() / 4;
        if (!avail) {
            if (fill < 48) {                   // nothing from the host: pad silence rather than replay old audio
                starved++;
                for (int i = 0; i < 48; i++) ring[wpos++ & (RING_N - 1)] = 128;
            }
            return;
        }
        if (want > avail) want = avail;
        static int16_t buf[CHUNK * 2];         // off the (small) core 0 stack
        uint32_t got = tud_audio_read(buf, (uint16_t)(want * 4)) / 4;
        static uint32_t lcg = 1;
        static float err;                      // noise-shaping error carried to the next sample
        float vol = gain_l + gain_r;           // host volume (mono), applied after the AGC
        float bal_l = vol > 0 ? gain_l / vol : 0.5f, bal_r = vol > 0 ? gain_r / vol : 0.5f;
        for (uint32_t i = 0; i < got; i++) {
            float x = (buf[2 * i] * bal_l + buf[2 * i + 1] * bal_r) * (1.0f / 32768.0f);
            if (agc_on) {
                float a = fabsf(x);
                env = a > env ? a : env * ENV_RELEASE;
                if (env > AGC_FLOOR) {
                    float t = AGC_TARGET / env;
                    if (t > AGC_MAX) t = AGC_MAX;
                    agc_gain += (t - agc_gain) * (t < agc_gain ? 0.01f : 0.0002f);   // duck fast, rise slowly
                }
                x = tanhf(x * agc_gain);
            }
            x *= vol;
            if (fabsf(x) > peak) peak = fabsf(x);
            lcg = lcg * 1664525u + 1013904223u;
            float d = ((int)(lcg >> 16 & 0xff) - (int)(lcg >> 24)) * (1.0f / 256.0f);   // TPDF, +-1 LSB
            float y = 128.0f + x * 126.0f + err;
            int v = (int)lrintf(y + d);
            v = v < 0 ? 0 : v > 255 ? 255 : v;
            err = y - (float)v;
            if (err > 1.0f) err = 1.0f; else if (err < -1.0f) err = -1.0f;   // after clipping, don't wind up
            ring[wpos++ & (RING_N - 1)] = (uint32_t)v;
        }
        frames_in += got;
        fill += got;
        if (!got) return;
    }
}

void usb_audio_status(void) {
    printf("USB audio  %s, 48 kHz, volume %+.1f dB%s, AGC %s (gain %+.1f dB), %lu frames, %lu underruns, "
           "%lu starved\n", running ? "STREAMING" : "idle", (volume[0] + (volume[1] + volume[2]) / 2) / 256.0f,
           mute[0] ? " (muted)" : "", agc_on ? "on" : "off", 20.0f * log10f(agc_gain), (unsigned long)frames_in,
           (unsigned long)underruns, (unsigned long)starved);
    uint slice = pwm_gpio_to_slice_num(pwm_pin);
    uint32_t lo = 255, hi = 0;                 // spread of the levels queued in the ring
    for (int i = 0; i < RING_N; i++) { uint32_t v = ring[i] & 0xff; if (v < lo) lo = v; if (v > hi) hi = v; }
    static uint32_t last_rpos, last_us;        // playback rate since the previous status (no blocking)
    uint32_t p = rpos, t = time_us_32();
    if (running && last_us && t != last_us)
        printf("           playback rate %.0f Hz (since the last status)\n",
               (double)(p - last_rpos) * 1e6 / (double)(t - last_us));
    last_rpos = p;
    last_us = t;
    printf("           USB FIFO %u of %u bytes (feedback aims for half), ", (unsigned)tud_audio_available(),
           (unsigned)CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ);
    printf("IRQ %s pos %lu, PWM slice %u level %lu, ring levels %lu..%lu, gains %.3f/%.3f\n",
           running ? "running" : "stopped", (unsigned long)read_pos(), slice,
           (unsigned long)(pwm_hw->slice[slice].cc & 0xffff), (unsigned long)lo, (unsigned long)hi,
           (double)gain_l, (double)gain_r);
}

// ---------------------------------------------------------------- TinyUSB audio class callbacks

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *req) {
    (void)rhport;
    if (tu_u16_low(req->wIndex) == usb_itf_audio_streaming) active = tu_u16_low(req->wValue) != 0;
    return true;
}

bool tud_audio_set_itf_close_EP_cb(uint8_t rhport, tusb_control_request_t const *req) {
    (void)rhport;
    if (tu_u16_low(req->wIndex) == usb_itf_audio_streaming && tu_u16_low(req->wValue) == 0) active = false;
    return true;
}

void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf, audio_feedback_params_t *p) {
    (void)func_id;
    (void)alt_itf;
    p->method = AUDIO_FEEDBACK_METHOD_FIFO_COUNT;
    p->sample_freq = RATE;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    audio_control_request_t const *req = (audio_control_request_t const *)p_request;
    if (req->bEntityID == UAC2_ENTITY_CLOCK) {
        if (req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ) {
            if (req->bRequest == AUDIO_CS_REQ_CUR) {
                audio_control_cur_4_t f = {.bCur = tu_htole32(RATE)};
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &f, sizeof f);
            }
            if (req->bRequest == AUDIO_CS_REQ_RANGE) {
                audio_control_range_4_n_t(1) r = {.wNumSubRanges = tu_htole16(1)};
                r.subrange[0].bMin = RATE;
                r.subrange[0].bMax = RATE;
                r.subrange[0].bRes = 0;
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &r, sizeof r);
            }
        } else if (req->bControlSelector == AUDIO_CS_CTRL_CLK_VALID && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_1_t v = {.bCur = 1};
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &v, sizeof v);
        }
        return false;
    }
    if (req->bEntityID == UAC2_ENTITY_FEATURE_UNIT && req->bChannelNumber < 3) {
        if (req->bControlSelector == AUDIO_FU_CTRL_MUTE && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_1_t m = {.bCur = mute[req->bChannelNumber]};
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &m, sizeof m);
        }
        if (req->bControlSelector == AUDIO_FU_CTRL_VOLUME) {
            if (req->bRequest == AUDIO_CS_REQ_RANGE) {
                audio_control_range_2_n_t(1) r = {.wNumSubRanges = tu_htole16(1)};
                r.subrange[0].bMin = tu_htole16(VOL_MIN);
                r.subrange[0].bMax = tu_htole16(VOL_MAX);
                r.subrange[0].bRes = tu_htole16(256);
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &r, sizeof r);
            }
            if (req->bRequest == AUDIO_CS_REQ_CUR) {
                audio_control_cur_2_t v = {.bCur = tu_htole16(volume[req->bChannelNumber])};
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &v, sizeof v);
            }
        }
    }
    return false;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *buf) {
    (void)rhport;
    audio_control_request_t const *req = (audio_control_request_t const *)p_request;
    if (req->bRequest != AUDIO_CS_REQ_CUR) return false;
    if (req->bEntityID == UAC2_ENTITY_CLOCK && req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ)
        return ((audio_control_cur_4_t const *)buf)->bCur == RATE;
    if (req->bEntityID == UAC2_ENTITY_FEATURE_UNIT && req->bChannelNumber < 3) {
        if (req->bControlSelector == AUDIO_FU_CTRL_MUTE) {
            mute[req->bChannelNumber] = ((audio_control_cur_1_t const *)buf)->bCur;
            update_gain();
            return true;
        }
        if (req->bControlSelector == AUDIO_FU_CTRL_VOLUME) {
            int16_t v = (int16_t)((audio_control_cur_2_t const *)buf)->bCur;
            volume[req->bChannelNumber] = v < VOL_MIN ? VOL_MIN : v > VOL_MAX ? VOL_MAX : v;
            update_gain();
            return true;
        }
    }
    return false;
}
