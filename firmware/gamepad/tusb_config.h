// TinyUSB config for the gamepad firmware: CDC console + HID (Pro Controller protocol) + UAC2 speaker.
// The SDK's stdio_usb rides on the CDC interface.
#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#include "usb_audio_desc.h"                  // firmware/bringup: the UAC2 speaker descriptor and entity IDs

#define CFG_TUSB_RHPORT0_MODE    (OPT_MODE_DEVICE)
#define CFG_TUD_ENDPOINT0_SIZE   64

#define CFG_TUD_CDC              1
#define CFG_TUD_MIDI             0
#define CFG_TUD_MSC              0
#define CFG_TUD_HID              1
#define CFG_TUD_VENDOR           0
#define CFG_TUD_AUDIO            1

#define CFG_TUD_CDC_RX_BUFSIZE   256
#define CFG_TUD_CDC_TX_BUFSIZE   2048
#define CFG_TUD_CDC_EP_BUFSIZE   64

#define CFG_TUD_HID_EP_BUFSIZE   64

// UAC2 speaker: as firmware/bringup/tusb_config.h (48 kHz stereo 16-bit, async with FIFO-count feedback)
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN                    TUD_AUDIO_SPEAKER_STEREO_FB_DESC_LEN
#define CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE             48000
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX               2
#define CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX       2
#define CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX               16
#define CFG_TUD_AUDIO_ENABLE_EP_OUT                      1
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX               TUD_AUDIO_EP_SIZE(CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE, \
                                                          CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX, CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX)
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ            (16 * CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX)
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP                 1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION  1
#define CFG_TUD_AUDIO_FUNC_1_N_AS_INT                    1
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ                 64

#endif
