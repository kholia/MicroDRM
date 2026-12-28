#include "usb_composite.h"

#include <stdarg.h>
#include <stdio.h>

#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tusb.h"

static usb_phy_handle_t s_usb_phy;
static usb_composite_cdc_rx_handler_t s_cdc_rx_handler;
static void *s_cdc_rx_context;

static void tinyusb_device_task(void *unused)
{
    (void)unused;
    for (;;) tud_task();
}

esp_err_t usb_composite_init(void)
{
    const usb_phy_config_t phy = {
        .controller = USB_PHY_CTRL_OTG,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .target = USB_PHY_TARGET_INT,
    };
    esp_err_t error = usb_new_phy(&phy, &s_usb_phy);
    if (error != ESP_OK) return error;

    if (!tusb_init()) {
        usb_del_phy(s_usb_phy);
        s_usb_phy = NULL;
        return ESP_FAIL;
    }

    const BaseType_t created = xTaskCreatePinnedToCore(
        tinyusb_device_task, "tinyusb", 4096, NULL,
        CONFIG_USB_IQ_TINYUSB_TASK_PRIORITY, NULL,
        CONFIG_USB_IQ_TINYUSB_TASK_CORE == -1 ? tskNO_AFFINITY
                                              : CONFIG_USB_IQ_TINYUSB_TASK_CORE);
    if (created != pdPASS) {
        usb_del_phy(s_usb_phy);
        s_usb_phy = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool usb_composite_cdc_connected(void)
{
    return tud_mounted() && tud_cdc_connected();
}

int usb_composite_cdc_printf(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    const int required = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (required <= 0 || !usb_composite_cdc_connected()) return required;

    size_t length = (size_t)required;
    if (length >= sizeof(line)) length = sizeof(line) - 1;
    (void)tud_cdc_write(line, (uint32_t)length);
    (void)tud_cdc_write_flush();
    return required;
}

void usb_composite_set_cdc_rx_handler(usb_composite_cdc_rx_handler_t handler,
                                      void *context)
{
    s_cdc_rx_handler = handler;
    s_cdc_rx_context = context;
}

void tud_cdc_rx_cb(uint8_t instance)
{
    uint8_t data[64];
    while (tud_cdc_n_available(instance)) {
        const uint32_t count = tud_cdc_n_read(instance, data, sizeof(data));
        if (count && s_cdc_rx_handler)
            s_cdc_rx_handler(data, count, s_cdc_rx_context);
    }
}
