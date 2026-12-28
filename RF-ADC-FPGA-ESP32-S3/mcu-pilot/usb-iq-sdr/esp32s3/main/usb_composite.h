#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

enum {
    ITF_NUM_CDC_CONTROL = 0,
    ITF_NUM_CDC_DATA,
    ITF_NUM_AUDIO_CONTROL,
    ITF_NUM_AUDIO_STREAMING_MIC,
    ITF_NUM_TOTAL,
};

esp_err_t usb_composite_init(void);
bool usb_composite_cdc_connected(void);
int usb_composite_cdc_printf(const char *format, ...)
    __attribute__((format(printf, 1, 2)));
typedef void (*usb_composite_cdc_rx_handler_t)(const uint8_t *data,
                                               size_t length, void *context);
void usb_composite_set_cdc_rx_handler(usb_composite_cdc_rx_handler_t handler,
                                      void *context);
