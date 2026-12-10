// USB audio output (UAC2 speaker) on the VIN PWM. See usb_audio.c.
#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include <stdbool.h>
#include "pico/types.h"
#include "hardware/dma.h"

// RP2350-E5: clear the enable bit before an abort, or a paced / chained channel can re-trigger and the abort
// never completes (dma_channel_abort would spin forever).
static inline void dma_stop(int ch) {
    hw_clear_bits(&dma_hw->ch[ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort((uint)ch);
}

void usb_audio_init(uint pwm_pin);   // after the PWM is set up and clk_sys is final
void usb_audio_task(void);           // every main-loop pass, after tud_task()
bool usb_audio_active(void);         // true while the host streams: the PWM is ours
void usb_audio_status(void);
void usb_audio_toggle_agc(void);   // console a
float usb_audio_peak(void);          // output level (0..1, after AGC and volume) since the last call

#endif
