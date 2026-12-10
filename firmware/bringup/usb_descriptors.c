// USB descriptors: CDC console + USB-MIDI (1 in, 1 out) + UAC2 stereo speaker, composite with IADs.
// VID/PID 1209:0002 is a pid.codes test ID: fine on the bench, not for anything distributed. (0001 was the
// CDC + MIDI build; a new PID keeps macOS from reusing its cached view of the old interface set.)

#include <string.h>
#include "tusb.h"
#include "pico/unique_id.h"

#define USB_VID 0x1209
#define USB_PID 0x0002

static const tusb_desc_device_t desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *)&desc_device;
}

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_MIDI, ITF_MIDI_STREAMING, ITF_AUDIO_CONTROL, ITF_AUDIO_STREAMING, ITF_TOTAL };

#define EP_CDC_NOTIF 0x81
#define EP_CDC_OUT   0x02
#define EP_CDC_IN    0x82
#define EP_MIDI_OUT  0x03
#define EP_MIDI_IN   0x83
#define EP_AUDIO_OUT 0x04
#define EP_AUDIO_FB  0x84

#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MIDI_DESC_LEN + TUD_AUDIO_SPEAKER_STEREO_FB_DESC_LEN)

static const uint8_t desc_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_LEN, 0x00, 100),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
    TUD_MIDI_DESCRIPTOR(ITF_MIDI, 5, EP_MIDI_OUT, EP_MIDI_IN, 64),
    TUD_AUDIO_SPEAKER_STEREO_FB_DESCRIPTOR(ITF_AUDIO_CONTROL, 6, CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX,
        CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX, EP_AUDIO_OUT, CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX, EP_AUDIO_FB, 3),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return desc_config;
}

static const char *const strings[] = {
    NULL,               // 0: language (handled below)
    "mGB",              // 1: manufacturer
    "mGB Cart",         // 2: product
    NULL,               // 3: serial (chip unique ID)
    "mGB Cart console", // 4: CDC
    "mGB Cart MIDI",    // 5: MIDI
    "mGB Cart",         // 6: audio (macOS shows this as the output device name)
};

static uint16_t desc_str[33];

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *s;
    uint8_t n;
    if (index == 0) {
        desc_str[1] = 0x0409;
        n = 1;
    } else {
        if (index >= sizeof strings / sizeof strings[0]) return NULL;
        if (index == 3) {
            pico_get_unique_board_id_string(serial, sizeof serial);
            s = serial;
        } else {
            s = strings[index];
        }
        n = (uint8_t)strlen(s);
        if (n > 32) n = 32;
        for (uint8_t i = 0; i < n; i++) desc_str[1 + i] = (uint8_t)s[i];
    }
    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return desc_str;
}

const uint8_t usb_itf_audio_streaming = ITF_AUDIO_STREAMING;
