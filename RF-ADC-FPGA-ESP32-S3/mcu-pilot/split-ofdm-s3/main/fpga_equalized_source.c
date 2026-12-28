#include "fpga_equalized_source.h"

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
#error "physical FPGA source requires the passive-config/shared SPI pins"
#endif
#ifndef DREAM_AGM_FPGA_SPI_CS_GPIO
#define DREAM_AGM_FPGA_SPI_CS_GPIO 9
#endif

static const char *TAG = "fpga-equalized";
static DMA_ATTR uint8_t rx_buffer[DREAM_FPGA_EQ_MAX_FRAME_BYTES + 4];
static uint32_t expected_sequence;
static bool have_sequence;
static uint32_t rejected_frames;
static uint32_t sequence_gaps;

int fpga_equalized_source_init(void) {
  const spi_bus_config_t bus = {
      .mosi_io_num = DREAM_AGM_FPGA_DATA0_GPIO,
      .miso_io_num = -1,
      .sclk_io_num = DREAM_AGM_FPGA_DCLK_GPIO,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .data4_io_num = -1,
      .data5_io_num = -1,
      .data6_io_num = -1,
      .data7_io_num = -1,
      .max_transfer_sz = sizeof(rx_buffer),
      .flags = 0,
      .isr_cpu_id = ESP_INTR_CPU_AFFINITY_AUTO,
      .intr_flags = 0,
  };
  const spi_slave_interface_config_t slave = {
      .spics_io_num = DREAM_AGM_FPGA_SPI_CS_GPIO,
      .flags = 0,
      .queue_size = 2,
      .mode = 0,
      .post_setup_cb = NULL,
      .post_trans_cb = NULL,
  };
  const esp_err_t error =
      spi_slave_initialize(SPI2_HOST, &bus, &slave, SPI_DMA_CH_AUTO);
  if (error != ESP_OK) {
    ESP_LOGE(TAG, "SPI slave initialization failed: %s", esp_err_to_name(error));
    return -1;
  }
  have_sequence = false;
  rejected_frames = 0;
  sequence_gaps = 0;
  ESP_LOGI(TAG,
           "FPGA DEQ1 source ready: CLK=GPIO%d DATA=GPIO%d CS=GPIO%d "
           "max-frame=%u bytes",
           DREAM_AGM_FPGA_DCLK_GPIO, DREAM_AGM_FPGA_DATA0_GPIO,
           DREAM_AGM_FPGA_SPI_CS_GPIO, (unsigned)DREAM_FPGA_EQ_MAX_FRAME_BYTES);
  return 0;
}

int fpga_equalized_source(dream_esp32_equalized_cell *cells,
                          size_t cell_capacity,
                          dream_esp32_equalized_frame *frame,
                          void *context) {
  (void)context;
  dream_fpga_eq_header wire_header;
  uint16_t count;
  size_t bytes;
  for (;;) {
    memset(rx_buffer, 0, sizeof(rx_buffer));
    spi_slave_transaction_t transaction = {
        .flags = 0,
        .length = sizeof(rx_buffer) * 8,
        .tx_length = 0,
        .rx_length = 0,
        .trans_len = 0,
        .tx_buffer = NULL,
        .rx_buffer = rx_buffer,
        .user = NULL,
    };
    const esp_err_t error =
        spi_slave_transmit(SPI2_HOST, &transaction, portMAX_DELAY);
    if (error != ESP_OK) {
      ESP_LOGE(TAG, "SPI receive failed: %s", esp_err_to_name(error));
      return -1;
    }
    bytes = transaction.trans_len / 8;
    count = bytes >= 14 ? dream_ofdm_get_u16(rx_buffer + 12) : 0;
    const bool valid = (transaction.trans_len & 7u) == 0 &&
        dream_fpga_eq_parse(rx_buffer, bytes, cell_capacity, &wire_header) == 0;
    if (valid)
      break;

    ++rejected_frames;
    if (rejected_frames <= 4 || (rejected_frames & 63u) == 0)
      ESP_LOGW(TAG,
               "discarding malformed DEQ1 frame bytes=%u bits=%u count=%u "
               "rejected=%u",
               (unsigned)bytes, (unsigned)transaction.trans_len,
               (unsigned)count, (unsigned)rejected_frames);
  }

  frame->sequence = wire_header.sequence;
  frame->sample_rate = 24000;
  frame->cell_count = wire_header.cell_count;
  frame->robustness_mode = wire_header.robustness_mode;
  frame->spectrum_occupancy = wire_header.spectrum_occupancy;
  frame->symbol_id = wire_header.symbol_id;
  if (have_sequence && frame->sequence != expected_sequence) {
    ++sequence_gaps;
    ESP_LOGW(TAG, "sequence discontinuity expected=%u received=%u gaps=%u",
             (unsigned)expected_sequence, (unsigned)frame->sequence,
             (unsigned)sequence_gaps);
  }
  have_sequence = true;
  expected_sequence = frame->sequence + 1;

  const uint8_t *payload = rx_buffer + DREAM_FPGA_EQ_HEADER_BYTES;
  for (uint16_t n = 0; n < count; ++n) {
    const int16_t i = (int16_t)dream_ofdm_get_u16(payload + 6 * n);
    const int16_t q = (int16_t)dream_ofdm_get_u16(payload + 6 * n + 2);
    const uint16_t channel = dream_ofdm_get_u16(payload + 6 * n + 4);
    cells[n].real = (float)i / 256.0f;
    cells[n].imag = (float)q / 256.0f;
    cells[n].channel = (float)channel / 256.0f;
  }
  if ((frame->sequence & 255u) == 0)
    ESP_LOGI(TAG, "DEQ1 seq=%u cells=%u symbol=%d mode=%u occupancy=%u",
             (unsigned)frame->sequence, (unsigned)count, frame->symbol_id,
             frame->robustness_mode, frame->spectrum_occupancy);
  return 0;
}
