#include <inttypes.h>
#include <string.h>

#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "spyserver_client.h"

static const char *TAG = "dream-live";
static EventGroupHandle_t wifi_events;
static const EventBits_t WIFI_READY = BIT0;
static const EventBits_t WIFI_FAILED = BIT1;
static const EventBits_t HOSTED_READY = BIT2;
static unsigned retries;

static void hosted_connect_task(void *arg) {
  (void)arg;
  const esp_err_t rc = esp_hosted_connect_to_slave();
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "ESP-Hosted connect failed: %s", esp_err_to_name(rc));
    xEventGroupSetBits(wifi_events, WIFI_FAILED);
  } else {
    xEventGroupSetBits(wifi_events, HOSTED_READY);
  }
  vTaskDelete(NULL);
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id,
                       void *data) {
  (void)arg;
  (void)data;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    if (retries++ < 8)
      esp_wifi_connect();
    else
      xEventGroupSetBits(wifi_events, WIFI_FAILED);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    retries = 0;
    xEventGroupSetBits(wifi_events, WIFI_READY);
  }
}

static void hosted_event(void *arg, esp_event_base_t base, int32_t id,
                         void *data) {
  (void)arg;
  (void)base;
  (void)data;
  if (id == ESP_HOSTED_EVENT_TRANSPORT_UP)
    xEventGroupSetBits(wifi_events, HOSTED_READY);
  else if (id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE ||
           id == ESP_HOSTED_EVENT_TRANSPORT_DOWN)
    xEventGroupSetBits(wifi_events, WIFI_FAILED);
}

static int connect_wifi(void) {
  esp_err_t rc = nvs_flash_init();
  if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    rc = nvs_flash_init();
  }
  ESP_ERROR_CHECK(rc);
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  wifi_events = xEventGroupCreate();
  if (wifi_events == NULL)
    return -1;
  ESP_ERROR_CHECK(esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID,
                                             hosted_event, NULL));
  /*
   * Keep the Hosted reconfigure loop off app_main.  In esp_hosted 2.12.12 the
   * transport-ready state is written by the SDIO receive task while the
   * reconfigure call polls it; running the call in its own task also lets the
   * ESP event loop deliver TRANSPORT_UP immediately.
   */
  if (xTaskCreate(hosted_connect_task, "hosted-connect", 4096, NULL, 8, NULL) !=
      pdPASS)
    return -2;
  EventBits_t bits = xEventGroupWaitBits(
      wifi_events, HOSTED_READY | WIFI_FAILED, pdFALSE, pdFALSE,
      pdMS_TO_TICKS(30000));
  if ((bits & HOSTED_READY) == 0)
    return -3;
  ESP_LOGI(TAG, "ESP-Hosted transport gate passed");
  if (esp_netif_create_default_wifi_sta() == NULL)
    return -4;
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             wifi_event, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             wifi_event, NULL));
  wifi_config_t config = {0};
  strlcpy((char *)config.sta.ssid, CONFIG_DREAM_WIFI_SSID,
          sizeof(config.sta.ssid));
  strlcpy((char *)config.sta.password, CONFIG_DREAM_WIFI_PASSWORD,
          sizeof(config.sta.password));
  config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  config.sta.failure_retry_cnt = 8;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
  ESP_ERROR_CHECK(esp_wifi_start());
  bits = xEventGroupWaitBits(
      wifi_events, WIFI_READY | WIFI_FAILED, pdFALSE, pdFALSE,
      pdMS_TO_TICKS(30000));
  return (bits & WIFI_READY) != 0 ? 0 : -5;
}

static void live_pilot_task(void *arg) {
  (void)arg;
  ESP_LOGI(TAG, "isolated live pilot: P4 -> ESP-Hosted C6 -> %s:%u",
           CONFIG_DREAM_SPYSERVER_HOST, CONFIG_DREAM_SPYSERVER_PORT);
  if (connect_wifi() != 0) {
    ESP_LOGE(TAG, "live emulator verdict=WIFI_FAIL");
    vTaskDelete(NULL);
    return;
  }
  ESP_LOGI(TAG, "Wi-Fi gate passed: SSID=%s", CONFIG_DREAM_WIFI_SSID);

  spy_capture_report report;
  const int rc = spyserver_capture(
      CONFIG_DREAM_SPYSERVER_HOST, CONFIG_DREAM_SPYSERVER_PORT,
      CONFIG_DREAM_SPYSERVER_FREQUENCY, CONFIG_DREAM_SPYSERVER_GAIN,
      CONFIG_DREAM_CAPTURE_COMPLEX_SAMPLES, &report);
  ESP_LOGI(TAG,
           "live IQ rc=%d samples=%" PRIu64 " energy=%" PRIu64
           " messages=%u dropped=%u seq=%u..%u",
           rc, report.complex_samples, report.iq_energy, report.messages,
           report.dropped_messages, report.first_sequence,
           report.last_sequence);
  if (rc == 0 &&
      report.complex_samples >= CONFIG_DREAM_CAPTURE_COMPLEX_SAMPLES &&
      report.iq_energy != 0) {
    ESP_LOGI(TAG, "live IQ gate passed");
    ESP_LOGI(TAG, "live emulator verdict=NETWORK_PASS");
  } else {
    ESP_LOGE(TAG, "live emulator verdict=IQ_FAIL");
  }
  vTaskDelete(NULL);
}

void app_main(void) {
  /* esp-emu's SDIO receive loop can remain continuously runnable. Keep the
   * pilot coordinator one priority above ESP-Hosted's priority-23 workers so
   * transport completion and RPC responses cannot starve it. */
  if (xTaskCreate(live_pilot_task, "live-pilot", 8192, NULL, 24, NULL) !=
      pdPASS)
    ESP_LOGE(TAG, "live emulator verdict=TASK_FAIL");
}
