#include "iq_packet.h"

#include <inttypes.h>
#include <stdlib.h>

#include "driver/gpio.h"
#include "driver/spi_slave.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    FPGA_RST = GPIO_NUM_8,
    FPGA_READY = GPIO_NUM_9,
    FPGA_CS = GPIO_NUM_10,
    FPGA_MOSI = GPIO_NUM_11,
    FPGA_SCK = GPIO_NUM_12,
    RX_SLOTS = 4,
    // Allow a guard word so an overlong frame cannot look valid.
    RX_BYTES = IQ_PACKET_BYTES + 4
};

static const char *TAG = "ms9280";
static DMA_ATTR uint8_t rx_data[RX_SLOTS][RX_BYTES];
static spi_slave_transaction_t rx_slots[RX_SLOTS];
static unsigned ready_level;

static void descriptor_armed(spi_slave_transaction_t *descriptor)
{
    (void)descriptor;
    ready_level ^= 1;
    gpio_set_level(FPGA_READY, ready_level);
}

void app_main(void)
{
    const gpio_config_t outputs = {
        .pin_bit_mask = (UINT64_C(1) << FPGA_RST) | (UINT64_C(1) << FPGA_READY),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&outputs));
    ESP_ERROR_CHECK(gpio_set_level(FPGA_RST, 1));
    ESP_ERROR_CHECK(gpio_set_level(FPGA_READY, 0));

    const spi_bus_config_t bus = {
        .mosi_io_num = FPGA_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = FPGA_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = RX_BYTES,
    };
    const spi_slave_interface_config_t device = {
        .spics_io_num = FPGA_CS,
        .mode = 0,
        .queue_size = RX_SLOTS,
        .post_setup_cb = descriptor_armed,
    };
    ESP_ERROR_CHECK(spi_slave_initialize(SPI2_HOST, &bus, &device, SPI_DMA_CH_AUTO));
    ESP_LOGI(TAG, "Octal PSRAM: %zu bytes. SPI waiting for FPGA I/Q.", esp_psram_get_size());
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_ERROR_CHECK(gpio_set_level(FPGA_RST, 0));
    for (unsigned i = 0; i < RX_SLOTS; ++i) {
        rx_slots[i].length = RX_BYTES * 8;
        rx_slots[i].rx_buffer = rx_data[i];
        ESP_ERROR_CHECK(spi_slave_queue_trans(SPI2_HOST, &rx_slots[i], portMAX_DELAY));
    }

    bool have_sequence = false;
    uint32_t expected = 0, last = 0;
    uint32_t good = 0, invalid = 0, lost = 0, reordered = 0, clipped = 0;
    uint32_t interval_good = 0;
    int peak_i = 0, peak_q = 0;
    int64_t report_time = esp_timer_get_time();
    for (;;) {
        spi_slave_transaction_t *done = NULL;
        const esp_err_t result =
            spi_slave_get_trans_result(SPI2_HOST, &done, pdMS_TO_TICKS(1000));
        if (result != ESP_ERR_TIMEOUT) {
            ESP_ERROR_CHECK(result);
            struct iq_packet packet;
            if (done->trans_len != IQ_PACKET_BYTES * 8 ||
                !iq_packet_parse(done->rx_buffer, done->trans_len / 8, &packet)) {
                ++invalid;
            } else {
                const uint32_t gap = packet.sequence - expected;
                if (have_sequence && gap < UINT32_C(0x80000000))
                    lost += gap;
                else if (have_sequence)
                    ++reordered;
                have_sequence = true;
                last = packet.sequence;
                expected = last + 1;
                ++good;
                ++interval_good;
                clipped += packet.overrange;
                for (unsigned i = 0; i < IQ_PAIRS; ++i) {
                    const int abs_i = abs(packet.samples[2 * i]);
                    const int abs_q = abs(packet.samples[2 * i + 1]);
                    if (abs_i > peak_i)
                        peak_i = abs_i;
                    if (abs_q > peak_q)
                        peak_q = abs_q;
                }
            }
            ESP_ERROR_CHECK(spi_slave_queue_trans(SPI2_HOST, done, portMAX_DELAY));
        }
        const int64_t now = esp_timer_get_time();
        if (now - report_time >= 1000000) {
            const uint32_t rate = (uint32_t)((uint64_t)interval_good * IQ_PAIRS *
                                            1000000 / (now - report_time));
            ESP_LOGI(TAG, "pairs/s=%" PRIu32 " seq=%" PRIu32 " good=%" PRIu32
                     " invalid=%" PRIu32 " lost=%" PRIu32 " reordered=%" PRIu32
                     " clipped=%" PRIu32 " peak=%d/%d",
                     rate, last, good, invalid, lost, reordered, clipped, peak_i, peak_q);
            report_time = now;
            interval_good = 0;
            peak_i = 0;
            peak_q = 0;
        }
    }
}
