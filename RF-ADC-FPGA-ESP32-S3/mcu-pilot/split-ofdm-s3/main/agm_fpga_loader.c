#include "agm_fpga_loader.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

extern const uint8_t agm_rbf_start[]
    asm("_binary_agm_fpga_image_rbf_start");
extern const uint8_t agm_rbf_end[]
    asm("_binary_agm_fpga_image_rbf_end");

static const char *TAG = "agm-fpga";

enum {
  RBF_CHUNK_BYTES = 4096,
  RESET_TIMEOUT_US = 10000,
  READY_TIMEOUT_US = 100000,
  CONF_DONE_EXTRA_BYTES = 128,
  STARTUP_CLOCK_BYTES = 8,
};

DMA_ATTR static uint8_t rbf_tx_buffer[RBF_CHUNK_BYTES];

static esp_err_t wait_gpio_level(gpio_num_t pin, int wanted,
                                 int64_t timeout_us) {
  const int64_t deadline = esp_timer_get_time() + timeout_us;
  do {
    if (gpio_get_level(pin) == wanted)
      return ESP_OK;
    esp_rom_delay_us(10);
  } while (esp_timer_get_time() < deadline);
  return ESP_ERR_TIMEOUT;
}

static esp_err_t send_bytes(spi_device_handle_t spi, const uint8_t *bytes,
                            size_t count) {
  while (count != 0) {
    const size_t chunk =
        count < sizeof(rbf_tx_buffer) ? count : sizeof(rbf_tx_buffer);
    memcpy(rbf_tx_buffer, bytes, chunk);
    spi_transaction_t transaction = {
        .length = chunk * 8u,
        .tx_buffer = rbf_tx_buffer,
    };
    const esp_err_t rc = spi_device_polling_transmit(spi, &transaction);
    if (rc != ESP_OK)
      return rc;
    if (gpio_get_level((gpio_num_t)DREAM_AGM_FPGA_NSTATUS_GPIO) == 0)
      return ESP_ERR_INVALID_RESPONSE;
    bytes += chunk;
    count -= chunk;
  }
  return ESP_OK;
}

esp_err_t agm_fpga_program_at_boot(void) {
  const gpio_num_t nconfig = (gpio_num_t)DREAM_AGM_FPGA_NCONFIG_GPIO;
  const gpio_num_t nstatus = (gpio_num_t)DREAM_AGM_FPGA_NSTATUS_GPIO;
  const gpio_num_t conf_done = (gpio_num_t)DREAM_AGM_FPGA_CONF_DONE_GPIO;
  const size_t rbf_bytes = (size_t)(agm_rbf_end - agm_rbf_start);
  if (rbf_bytes != (size_t)DREAM_AGM_FPGA_RBF_BYTES) {
    ESP_LOGE(TAG, "embedded RBF length mismatch: linker=%u build=%u",
             (unsigned)rbf_bytes, (unsigned)DREAM_AGM_FPGA_RBF_BYTES);
    return ESP_ERR_INVALID_SIZE;
  }

  const gpio_config_t inputs = {
      .pin_bit_mask = (1ULL << nstatus) | (1ULL << conf_done),
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_RETURN_ON_ERROR(gpio_config(&inputs), TAG, "status GPIO setup");
  const gpio_config_t control = {
      .pin_bit_mask = 1ULL << nconfig,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_RETURN_ON_ERROR(gpio_config(&control), TAG, "nCONFIG GPIO setup");
  ESP_RETURN_ON_ERROR(gpio_set_level(nconfig, 1), TAG, "nCONFIG high");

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
      .max_transfer_sz = RBF_CHUNK_BYTES,
  };
  esp_err_t rc = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "passive-serial SPI bus setup failed: %s",
             esp_err_to_name(rc));
    return rc;
  }
  const spi_device_interface_config_t device = {
      .clock_speed_hz = DREAM_AGM_FPGA_CLOCK_HZ,
      .mode = 0,
      .spics_io_num = -1,
      .queue_size = 1,
      .flags = SPI_DEVICE_TXBIT_LSBFIRST,
  };
  spi_device_handle_t spi = NULL;
  rc = spi_bus_add_device(SPI2_HOST, &device, &spi);
  if (rc != ESP_OK)
    goto out_bus;

  ESP_LOGI(TAG,
           "configuring AGM PS image: bytes=%u sha256=%s DCLK=%u Hz; "
           "nCONFIG=%d nSTATUS=%d CONF_DONE=%d DCLK=%d DATA0=%d",
           (unsigned)rbf_bytes, DREAM_AGM_FPGA_RBF_SHA256,
           (unsigned)DREAM_AGM_FPGA_CLOCK_HZ, (int)nconfig, (int)nstatus,
           (int)conf_done, DREAM_AGM_FPGA_DCLK_GPIO,
           DREAM_AGM_FPGA_DATA0_GPIO);

  /* AGM's PS mode follows the Altera-compatible RBF convention: assert
   * nCONFIG, wait for nSTATUS to acknowledge reset, release nCONFIG, then
   * clock each RBF byte least-significant-bit first on DATA0/DCLK. */
  rc = gpio_set_level(nconfig, 0);
  if (rc == ESP_OK)
    rc = wait_gpio_level(nstatus, 0, RESET_TIMEOUT_US);
  esp_rom_delay_us(10);
  if (rc == ESP_OK)
    rc = gpio_set_level(nconfig, 1);
  if (rc == ESP_OK)
    rc = wait_gpio_level(nstatus, 1, READY_TIMEOUT_US);
  if (rc == ESP_OK && gpio_get_level(conf_done) != 0)
    rc = ESP_ERR_INVALID_STATE;
  if (rc == ESP_OK)
    rc = send_bytes(spi, agm_rbf_start, rbf_bytes);

  /* A valid image normally raises CONF_DONE on its final data clocks. Permit
   * a bounded all-ones postamble, then provide 64 startup clocks after it is
   * observed, as required before relying on user-mode logic. */
  static const uint8_t ones[CONF_DONE_EXTRA_BYTES] = {
      [0 ... CONF_DONE_EXTRA_BYTES - 1] = 0xff,
  };
  for (unsigned i = 0;
       rc == ESP_OK && gpio_get_level(conf_done) == 0 &&
       i < CONF_DONE_EXTRA_BYTES;
       ++i)
    rc = send_bytes(spi, ones, 1);
  if (rc == ESP_OK && gpio_get_level(conf_done) == 0)
    rc = ESP_ERR_TIMEOUT;
  if (rc == ESP_OK)
    rc = send_bytes(spi, ones, STARTUP_CLOCK_BYTES);
  if (rc == ESP_OK &&
      (gpio_get_level(nstatus) == 0 || gpio_get_level(conf_done) == 0))
    rc = ESP_ERR_INVALID_RESPONSE;

  if (rc == ESP_OK) {
    ESP_LOGI(TAG, "AGM configuration accepted: nSTATUS=1 CONF_DONE=1");
  } else {
    ESP_LOGE(TAG, "AGM configuration failed: %s nSTATUS=%d CONF_DONE=%d",
             esp_err_to_name(rc), gpio_get_level(nstatus),
             gpio_get_level(conf_done));
    /* Hold the fabric reset after any incomplete or rejected load. */
    gpio_set_level(nconfig, 0);
  }

  spi_bus_remove_device(spi);
out_bus:
  spi_bus_free(SPI2_HOST);
  /* These are dual-purpose FPGA configuration/user-transport nets. Return
   * both to high impedance before the FPGA's delayed output enable expires. */
  const esp_err_t dclk_release = gpio_reset_pin(
      (gpio_num_t)DREAM_AGM_FPGA_DCLK_GPIO);
  const esp_err_t data_release = gpio_reset_pin(
      (gpio_num_t)DREAM_AGM_FPGA_DATA0_GPIO);
  if (rc == ESP_OK && dclk_release != ESP_OK)
    rc = dclk_release;
  if (rc == ESP_OK && data_release != ESP_OK)
    rc = data_release;
  return rc;
}
