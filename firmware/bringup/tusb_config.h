// TinyUSB config: composite CDC (console) + USB-MIDI (FW-U1). The SDK's stdio_usb rides on the CDC interface.
#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#define CFG_TUSB_RHPORT0_MODE    (OPT_MODE_DEVICE)
#define CFG_TUD_ENDPOINT0_SIZE   64

#define CFG_TUD_CDC              1
#define CFG_TUD_MIDI             1
#define CFG_TUD_MSC              0
#define CFG_TUD_HID              0
#define CFG_TUD_VENDOR           0

#define CFG_TUD_CDC_RX_BUFSIZE   256
#define CFG_TUD_CDC_TX_BUFSIZE   2048
#define CFG_TUD_CDC_EP_BUFSIZE   64

#define CFG_TUD_MIDI_RX_BUFSIZE  512
#define CFG_TUD_MIDI_TX_BUFSIZE  64
#define CFG_TUD_MIDI_EP_BUFSIZE  64

#endif
