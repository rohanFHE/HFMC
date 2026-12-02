// USB descriptors: a single CDC serial port (spec section 1).

#include <string.h>

#include "config.h"
#include "pico/unique_id.h"
#include "tusb.h"

enum { ITF_NUM_CDC = 0, ITF_NUM_CDC_DATA, ITF_NUM_TOTAL };
enum { STR_LANGID = 0, STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL, STR_CDC };

#define EP_CDC_NOTIF    0x81
#define EP_CDC_OUT      0x02
#define EP_CDC_IN       0x82

static const tusb_desc_device_t device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_MISC,          // IAD, as CDC needs
    .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol    = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = USB_VID,
    .idProduct          = USB_PID,
    .bcdDevice          = 0x0100,
    .iManufacturer      = STR_MANUFACTURER,
    .iProduct           = STR_PRODUCT,
    .iSerialNumber      = STR_SERIAL,
    .bNumConfigurations = 1,
};

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC, STR_CDC, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&device_desc;
}

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return config_desc;
}

static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];

const char *app_board_id(void)
{
    if (!serial[0])
        pico_get_unique_board_id_string(serial, sizeof serial);     // uppercase hex
    return serial;
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t buf[40];
    const char *s;

    switch (index) {
    case STR_LANGID:
        buf[0] = (TUSB_DESC_STRING << 8) | 4;
        buf[1] = 0x0409;                    // English
        return buf;
    case STR_MANUFACTURER: s = USB_MANUFACTURER; break;
    case STR_PRODUCT:      s = USB_PRODUCT; break;
    case STR_SERIAL:       s = app_board_id(); break;
    case STR_CDC:          s = USB_PRODUCT; break;
    default:               return NULL;
    }

    size_t n = strlen(s);
    if (n > 39) n = 39;
    for (size_t i = 0; i < n; i++) buf[1 + i] = (uint8_t)s[i];
    buf[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return buf;
}
