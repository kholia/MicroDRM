#include "ms9280_stream.h"

#include "iq_packet.h"

#include <inttypes.h>
#include "dream_fixed.h"
#include "sdkconfig.h"

#include "driver/gpio.h"
#include "driver/spi_slave.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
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

void ms9280_stream_task(void *context)
{
    StreamBufferHandle_t stream = context;
    dream_q15_mixer mixer;
    const int mixer_status = dream_q15_mixer_init(
        &mixer, DREAM_LIVE_SIGNAL_RATE, CONFIG_DREAM_FRONTEND_OFFSET_HZ,
        CONFIG_DREAM_FRONTEND_GAIN_SHIFT);
    ESP_ERROR_CHECK(mixer_status == 0 ? ESP_OK : ESP_ERR_INVALID_ARG);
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
    ESP_LOGI(TAG, "SPI waiting for FPGA I/Q at 48 ksps");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_ERROR_CHECK(gpio_set_level(FPGA_RST, 0));
    for (unsigned i = 0; i < RX_SLOTS; ++i) {
        rx_slots[i].length = RX_BYTES * 8;
        rx_slots[i].rx_buffer = rx_data[i];
        ESP_ERROR_CHECK(spi_slave_queue_trans(SPI2_HOST, &rx_slots[i], portMAX_DELAY));
    }

    bool have_sequence = false;
    uint32_t expected = 0;
    uint32_t good = 0, invalid = 0, lost = 0, reordered = 0, clipped = 0;
    uint32_t interval_good = 0, ring_drops = 0;
    int16_t shifted[2 * IQ_PAIRS];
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
                if (have_sequence && gap >= UINT32_C(0x80000000)) {
                    ++reordered;
                } else {
                    if (have_sequence) {
                        lost += gap;
                        // Keep the rotation tied to the CPLD sample clock across gaps.
                        const int skipped = (gap % DREAM_Q15_MIX_PHASES) * IQ_PAIRS;
                        const int phase = mixer.mix_phase + skipped * mixer.mix_step;
                        mixer.mix_phase = (phase % DREAM_Q15_MIX_PHASES +
                                           DREAM_Q15_MIX_PHASES) % DREAM_Q15_MIX_PHASES;
                    }
                    have_sequence = true;
                    expected = packet.sequence + 1;
                    ++good;
                    ++interval_good;
                    clipped += packet.overrange;

                    const int32_t pairs = dream_q15_mixer_process(
                        &mixer, packet.samples, IQ_PAIRS, shifted, IQ_PAIRS);
                    ESP_ERROR_CHECK(pairs == IQ_PAIRS ? ESP_OK : ESP_FAIL);
                    // Preserve DMA cadence and I/Q pairing if Dream falls behind.
                    if (xStreamBufferSpacesAvailable(stream) < sizeof shifted) {
                        ++ring_drops;
                    } else {
                        const size_t sent =
                            xStreamBufferSend(stream, shifted, sizeof shifted, 0);
                        ESP_ERROR_CHECK(sent == sizeof shifted ? ESP_OK : ESP_FAIL);
                    }
                }
            }
            ESP_ERROR_CHECK(spi_slave_queue_trans(SPI2_HOST, done, portMAX_DELAY));
        }
        const int64_t now = esp_timer_get_time();
        if (now - report_time >= 1000000) {
            const uint32_t rate = (uint32_t)((uint64_t)interval_good * IQ_PAIRS *
                                            1000000 / (now - report_time));
            ESP_LOGI(TAG, "pairs/s=%" PRIu32 " good=%" PRIu32
                     " invalid=%" PRIu32 " lost=%" PRIu32 " reordered=%" PRIu32
                     " adc-overrange=%" PRIu32 " ring-drops=%" PRIu32,
                     rate, good, invalid, lost, reordered, clipped, ring_drops);
            report_time = now;
            interval_good = 0;
        }
    }
}
