/* TinyUSB descriptors for one CDC ACM console plus one stereo UAC2 mic. */
#include <string.h>

#include "tusb.h"
#include "usb_composite.h"

enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_CDC,
    STRID_AUDIO_CONTROL,
    STRID_AUDIO_MIC,
};

enum {
    EPNUM_CDC_NOTIF = 0x81,
    EPNUM_CDC_OUT = 0x02,
    EPNUM_CDC_IN = 0x82,
    EPNUM_AUDIO_IN = 0x83,
};

static const tusb_desc_device_t s_device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = CONFIG_USB_IQ_USB_VID,
    .idProduct = CONFIG_USB_IQ_USB_PID,
    .bcdDevice = 0x0201,
    .iManufacturer = STRID_MANUFACTURER,
    .iProduct = STRID_PRODUCT,
    .iSerialNumber = STRID_SERIAL,
    .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&s_device_descriptor;
}

/* UAC2 capture-only topology: fixed clock -> stereo input -> USB stream. */
#define TUD_AUDIO20_MIC_STEREO_DESC_LEN ( \
    TUD_AUDIO20_DESC_IAD_LEN + \
    TUD_AUDIO20_DESC_STD_AC_LEN + \
    TUD_AUDIO20_DESC_CS_AC_LEN + \
    TUD_AUDIO20_DESC_CLK_SRC_LEN + \
    TUD_AUDIO20_DESC_INPUT_TERM_LEN + \
    TUD_AUDIO20_DESC_OUTPUT_TERM_LEN + \
    TUD_AUDIO20_DESC_STD_AS_LEN + \
    TUD_AUDIO20_DESC_STD_AS_LEN + \
    TUD_AUDIO20_DESC_CS_AS_INT_LEN + \
    TUD_AUDIO20_DESC_TYPE_I_FORMAT_LEN + \
    TUD_AUDIO20_DESC_STD_AS_ISO_EP_LEN + \
    TUD_AUDIO20_DESC_CS_AS_ISO_EP_LEN)

#define TUD_AUDIO20_MIC_STEREO_DESCRIPTOR(_itf, _str, _ep, _epsize) \
    TUD_AUDIO20_DESC_IAD(_itf, 2, 0), \
    TUD_AUDIO20_DESC_STD_AC(_itf, 0, _str), \
    TUD_AUDIO20_DESC_CS_AC(0x0200, AUDIO20_FUNC_MICROPHONE, \
        TUD_AUDIO20_DESC_CLK_SRC_LEN + TUD_AUDIO20_DESC_INPUT_TERM_LEN + \
        TUD_AUDIO20_DESC_OUTPUT_TERM_LEN, \
        AUDIO20_CS_AS_INTERFACE_CTRL_LATENCY_POS), \
    TUD_AUDIO20_DESC_CLK_SRC(4, AUDIO20_CLOCK_SOURCE_ATT_INT_FIX_CLK, \
        AUDIO20_CTRL_R << AUDIO20_CLOCK_SOURCE_CTRL_CLK_FRQ_POS, 1, 0), \
    TUD_AUDIO20_DESC_INPUT_TERM(1, AUDIO_TERM_TYPE_IN_GENERIC_MIC, 3, 4, 2, \
        AUDIO20_CHANNEL_CONFIG_NON_PREDEFINED, 0, AUDIO20_CTRL_NONE, 0), \
    TUD_AUDIO20_DESC_OUTPUT_TERM(3, AUDIO_TERM_TYPE_USB_STREAMING, 1, 1, 4, \
        0, 0), \
    TUD_AUDIO20_DESC_STD_AS_INT((_itf) + 1, 0, 0, 0), \
    TUD_AUDIO20_DESC_STD_AS_INT((_itf) + 1, 1, 1, 0), \
    TUD_AUDIO20_DESC_CS_AS_INT(3, AUDIO20_CTRL_NONE, AUDIO20_FORMAT_TYPE_I, \
        AUDIO20_DATA_FORMAT_TYPE_I_PCM, 2, \
        AUDIO20_CHANNEL_CONFIG_NON_PREDEFINED, 0), \
    TUD_AUDIO20_DESC_TYPE_I_FORMAT(2, 16), \
    TUD_AUDIO20_DESC_STD_AS_ISO_EP(_ep, \
        TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ASYNCHRONOUS | \
        TUSB_ISO_EP_ATT_DATA, _epsize, 1), \
    TUD_AUDIO20_DESC_CS_AS_ISO_EP( \
        AUDIO20_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK, AUDIO20_CTRL_NONE, \
        AUDIO20_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0)

#define CONFIG_TOTAL_LENGTH \
    (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + \
     TUD_AUDIO20_MIC_STEREO_DESC_LEN)

static const uint8_t s_configuration_descriptor[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LENGTH,
                          TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_CDC_DESCRIPTOR(ITF_NUM_CDC_CONTROL, STRID_CDC, EPNUM_CDC_NOTIF, 8,
                       EPNUM_CDC_OUT, EPNUM_CDC_IN, 64),
    TUD_AUDIO20_MIC_STEREO_DESCRIPTOR(
        ITF_NUM_AUDIO_CONTROL, STRID_AUDIO_CONTROL, EPNUM_AUDIO_IN,
        CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX),
};

_Static_assert(sizeof(s_configuration_descriptor) == CONFIG_TOTAL_LENGTH,
               "composite USB descriptor length mismatch");

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return s_configuration_descriptor;
}

static const char *const s_strings[] = {
    (const char[]){0x09, 0x04},
    CONFIG_USB_IQ_USB_MANUFACTURER,
    CONFIG_USB_IQ_USB_PRODUCT,
    CONFIG_USB_IQ_USB_SERIAL,
    "Dream debug console",
    "Dream UAC2 control",
    "Dream stereo IQ microphone",
};

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t descriptor[32];
    uint8_t count;

    if (index == STRID_LANGID) {
        memcpy(&descriptor[1], s_strings[0], 2);
        count = 1;
    } else {
        if (index >= sizeof(s_strings) / sizeof(s_strings[0])) return NULL;
        const char *string = s_strings[index];
        count = (uint8_t)strlen(string);
        if (count > 31) count = 31;
        for (uint8_t i = 0; i < count; ++i) descriptor[1 + i] = string[i];
    }
    descriptor[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * count + 2));
    return descriptor;
}
