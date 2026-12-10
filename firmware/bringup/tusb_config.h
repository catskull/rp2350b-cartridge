// TinyUSB config: composite CDC (console) + USB-MIDI (FW-U1) + UAC2 speaker (FW-A3).
// The SDK's stdio_usb rides on the CDC interface.
#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#include "usb_audio_desc.h"

#define CFG_TUSB_RHPORT0_MODE    (OPT_MODE_DEVICE)
#define CFG_TUD_ENDPOINT0_SIZE   64

#define CFG_TUD_CDC              1
#define CFG_TUD_MIDI             1
#define CFG_TUD_MSC              0
#define CFG_TUD_HID              0
#define CFG_TUD_VENDOR           0
#define CFG_TUD_AUDIO            1

#define CFG_TUD_CDC_RX_BUFSIZE   256
#define CFG_TUD_CDC_TX_BUFSIZE   2048
#define CFG_TUD_CDC_EP_BUFSIZE   64

#define CFG_TUD_MIDI_RX_BUFSIZE  512
#define CFG_TUD_MIDI_TX_BUFSIZE  64
#define CFG_TUD_MIDI_EP_BUFSIZE  64

// UAC2 speaker: 48 kHz stereo 16-bit, asynchronous with a feedback endpoint (FIFO-count method).
// Full speed on macOS wants the 3-byte 10.14 feedback format: always on (this cart is used with a Mac).
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN                    TUD_AUDIO_SPEAKER_STEREO_FB_DESC_LEN
#define CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE             48000
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX               2
#define CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX       2
#define CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX               16
#define CFG_TUD_AUDIO_ENABLE_EP_OUT                      1
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX               TUD_AUDIO_EP_SIZE(CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE, \
                                                          CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX, CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX)
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ            (16 * CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX)   // ~16 ms
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP                 1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION  1
#define CFG_TUD_AUDIO_FUNC_1_N_AS_INT                    1
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ                 64

#endif
