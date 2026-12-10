// TinyUSB config for the Doom firmware: the SDK's stdio_usb device (CDC console + reset interface). Found ahead
// of rp2040-doom's own tusb_config.h, which is for its USB keyboard host mode.
#ifndef _GB_DOOM_TUSB_CONFIG_H
#define _GB_DOOM_TUSB_CONFIG_H
#include "pico/stdio_usb.h"
#define CFG_TUSB_RHPORT0_MODE   (OPT_MODE_DEVICE)
#define CFG_TUD_CDC             (1)
#define CFG_TUD_CDC_RX_BUFSIZE  (64)
#define CFG_TUD_CDC_TX_BUFSIZE  (1024)
#define CFG_TUD_CDC_EP_BUFSIZE  (64)
#define CFG_TUD_VENDOR          (0)
#endif
