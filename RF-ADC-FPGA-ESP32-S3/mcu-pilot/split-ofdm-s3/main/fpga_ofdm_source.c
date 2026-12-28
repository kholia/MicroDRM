#include "fpga_ofdm_source.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/spi_slave.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "ofdm_wire.h"

#ifndef DREAM_AGM_FPGA_DCLK_GPIO
#error "physical FPGA OFDM source requires shared configuration/SPI pins"
#endif

static const char *TAG = "fpga-ofdm";
static DMA_ATTR uint8_t rx_buffer[DREAM_FPGA_FFT_MAX_FRAME_BYTES + 4];
static uint32_t expected_sequence, rejected_frames, sequence_gaps;
static bool have_sequence;

int fpga_ofdm_source_init(void) {
  const spi_bus_config_t bus = {
      .mosi_io_num = DREAM_AGM_FPGA_DATA0_GPIO,
      .miso_io_num = -1,
      .sclk_io_num = DREAM_AGM_FPGA_DCLK_GPIO,
      .quadwp_io_num = -1, .quadhd_io_num = -1,
      .data4_io_num = -1, .data5_io_num = -1,
      .data6_io_num = -1, .data7_io_num = -1,
      .max_transfer_sz = sizeof(rx_buffer),
      .flags = 0, .isr_cpu_id = ESP_INTR_CPU_AFFINITY_AUTO, .intr_flags = 0,
  };
  const spi_slave_interface_config_t slave = {
      .spics_io_num = DREAM_AGM_FPGA_SPI_CS_GPIO,
      .flags = 0, .queue_size = 2, .mode = 0,
      .post_setup_cb = NULL, .post_trans_cb = NULL,
  };
  const esp_err_t rc =
      spi_slave_initialize(SPI2_HOST, &bus, &slave, SPI_DMA_CH_AUTO);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "SPI slave initialization failed: %s", esp_err_to_name(rc));
    return -1;
  }
  have_sequence = false;
  rejected_frames = sequence_gaps = 0;
  ESP_LOGI(TAG,
           "FPGA DFT1 source ready: CLK=GPIO%d DATA=GPIO%d CS=GPIO%d "
           "max-frame=%u bytes",
           DREAM_AGM_FPGA_DCLK_GPIO, DREAM_AGM_FPGA_DATA0_GPIO,
           DREAM_AGM_FPGA_SPI_CS_GPIO,
           (unsigned)DREAM_FPGA_FFT_MAX_FRAME_BYTES);
  return 0;
}

int fpga_ofdm_source(int16_t *carriers, size_t carrier_capacity,
                     dream_esp32_ofdm_frame *frame, void *context) {
  (void)context;
  dream_fpga_fft_header wire_header;
  size_t bytes;
  for (;;) {
    memset(rx_buffer, 0, sizeof(rx_buffer));
    spi_slave_transaction_t transaction = {
        .length = sizeof(rx_buffer) * 8, .rx_buffer = rx_buffer,
    };
    const esp_err_t rc =
        spi_slave_transmit(SPI2_HOST, &transaction, portMAX_DELAY);
    if (rc != ESP_OK) {
      ESP_LOGE(TAG, "SPI receive failed: %s", esp_err_to_name(rc));
      return -1;
    }
    bytes = transaction.trans_len / 8;
    const int parse = (transaction.trans_len & 7u) == 0
        ? dream_fpga_fft_parse(rx_buffer, bytes, carrier_capacity, &wire_header)
        : -1;
    if (parse == 0)
      break;
    ++rejected_frames;
    if (rejected_frames <= 4 || (rejected_frames & 63u) == 0)
      ESP_LOGW(TAG, "discarding malformed DFT1 frame bytes=%u rc=%d rejected=%u",
               (unsigned)bytes, parse, (unsigned)rejected_frames);
  }

  frame->sequence = wire_header.sequence;
  frame->sample_rate = 24000;
  frame->carrier_count = wire_header.carrier_count;
  frame->robustness_mode = wire_header.robustness_mode;
  frame->spectrum_occupancy = wire_header.spectrum_occupancy;
  frame->time_correction = wire_header.time_correction;
  if (have_sequence && frame->sequence != expected_sequence) {
    ++sequence_gaps;
    ESP_LOGW(TAG, "sequence discontinuity expected=%u received=%u gaps=%u",
             (unsigned)expected_sequence, (unsigned)frame->sequence,
             (unsigned)sequence_gaps);
  }
  have_sequence = true;
  expected_sequence = frame->sequence + 1;
  const uint8_t *payload = rx_buffer + DREAM_FPGA_FFT_HEADER_BYTES;
  for (uint16_t n = 0; n < wire_header.carrier_count; ++n) {
    carriers[2 * n] = (int16_t)dream_ofdm_get_u16(payload + 4 * n);
    carriers[2 * n + 1] = (int16_t)dream_ofdm_get_u16(payload + 4 * n + 2);
  }
  if ((frame->sequence & 255u) == 0)
    ESP_LOGI(TAG, "DFT1 seq=%u carriers=%u mode=%u occupancy=%u",
             (unsigned)frame->sequence, (unsigned)frame->carrier_count,
             frame->robustness_mode, frame->spectrum_occupancy);
  return 0;
}
