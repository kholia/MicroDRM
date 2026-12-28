#include "external_fpga_control.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "external-fpga";

esp_err_t external_fpga_prepare(void) {
  const gpio_num_t reset = (gpio_num_t)DREAM_EXTERNAL_FPGA_RESET_GPIO;
  const gpio_num_t locked = (gpio_num_t)DREAM_EXTERNAL_FPGA_LOCK_GPIO;
  const gpio_config_t reset_config = {
      .pin_bit_mask = 1ULL << reset,
      .mode = GPIO_MODE_OUTPUT_OD,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  const gpio_config_t lock_config = {
      .pin_bit_mask = 1ULL << locked,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_ENABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };

  ESP_RETURN_ON_ERROR(gpio_config(&reset_config), TAG,
                      "could not configure FPGA reset");
  ESP_RETURN_ON_ERROR(gpio_set_level(reset, 0), TAG,
                      "could not assert FPGA reset");
  ESP_RETURN_ON_ERROR(gpio_config(&lock_config), TAG,
                      "could not configure FPGA lock input");

  const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(2000);
  while (!gpio_get_level(locked)) {
    if ((int32_t)(xTaskGetTickCount() - deadline) >= 0) {
      ESP_LOGE(TAG, "PLL lock stayed low on GPIO%d", (int)locked);
      return ESP_ERR_TIMEOUT;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }

  ESP_RETURN_ON_ERROR(gpio_set_level(reset, 1), TAG,
                      "could not release FPGA reset");
  vTaskDelay(pdMS_TO_TICKS(10));
  if (!gpio_get_level(locked)) {
    ESP_LOGE(TAG, "PLL lock dropped while releasing reset");
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "JTAG-configured FPGA ready: RESET_N=GPIO%d LOCK=GPIO%d",
           (int)reset, (int)locked);
  return ESP_OK;
}
