#include "pcm5102_output.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

enum {
  PCM_SAMPLE_RATE = 48000,
  PCM_CHANNELS = 2,
  PCM_BITS = 16,
  I2S_DMA_DESC_NUM = 16,
  I2S_DMA_FRAME_NUM = 512,
  I2S_DRAIN_CHUNK_BYTES = 4092,
  I2S_DRAIN_CHUNKS = 10,
  I2S_TIMEOUT_MS = 1000,
};

struct pcm5102_output {
  i2s_chan_handle_t tx;
  uint64_t i2s_bytes_written;
  uint64_t pcm_bytes_accepted;
  uint64_t write_elapsed_us;
  uint32_t max_write_us;
  uint32_t preload_bytes;
  uint32_t driver_write_calls;
  uint32_t blocks_written;
  bool channel_enabled;
};

static const char *TAG = "pcm5102";

static int write_all(pcm5102_output *output, const uint8_t *data,
                     size_t length) {
  while (length != 0) {
    size_t written = 0;
    const int64_t started_us = esp_timer_get_time();
    const esp_err_t rc = i2s_channel_write(output->tx, data, length, &written,
                                           I2S_TIMEOUT_MS);
    const uint32_t elapsed_us = (uint32_t)(esp_timer_get_time() - started_us);
    output->write_elapsed_us += elapsed_us;
    if (elapsed_us > output->max_write_us)
      output->max_write_us = elapsed_us;
    ++output->driver_write_calls;
    if (rc != ESP_OK || written == 0) {
      ESP_LOGE(TAG, "I2S write failed: %s, wrote %u of %u bytes",
               esp_err_to_name(rc), (unsigned)written, (unsigned)length);
      return -1;
    }
    data += written;
    length -= written;
    output->i2s_bytes_written += written;
  }
  return 0;
}

int pcm5102_output_open(pcm5102_output **result) {
  if (result == NULL)
    return -1;
  *result = NULL;

  pcm5102_output *output = heap_caps_calloc(
      1, sizeof(*output), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (output == NULL)
    return -1;

  i2s_chan_config_t channel_config =
      I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
  channel_config.dma_desc_num = I2S_DMA_DESC_NUM;
  channel_config.dma_frame_num = I2S_DMA_FRAME_NUM;
  esp_err_t rc = i2s_new_channel(&channel_config, &output->tx, NULL);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "I2S channel allocation failed: %s", esp_err_to_name(rc));
    heap_caps_free(output);
    return -1;
  }

  const i2s_std_config_t i2s_config = {
      .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(PCM_SAMPLE_RATE),
      .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
          I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
      .gpio_cfg = {
          .mclk = I2S_GPIO_UNUSED,
          .bclk = CONFIG_DREAM_PCM5102_BCLK_GPIO,
          .ws = CONFIG_DREAM_PCM5102_WS_GPIO,
          .dout = CONFIG_DREAM_PCM5102_DOUT_GPIO,
          .din = I2S_GPIO_UNUSED,
          .invert_flags = {
              .mclk_inv = false,
              .bclk_inv = false,
              .ws_inv = false,
          },
      },
  };
  rc = i2s_channel_init_std_mode(output->tx, &i2s_config);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "I2S initialization failed: %s", esp_err_to_name(rc));
    i2s_del_channel(output->tx);
    heap_caps_free(output);
    return -1;
  }

  ESP_LOGI(TAG,
           "PCM5102A ready: 48000 Hz, signed 16-bit stereo Philips I2S; "
           "MCLK=disabled BCK=GPIO%d LRCK=GPIO%d DIN=GPIO%d",
           CONFIG_DREAM_PCM5102_BCLK_GPIO, CONFIG_DREAM_PCM5102_WS_GPIO,
           CONFIG_DREAM_PCM5102_DOUT_GPIO);
  ESP_LOGI(TAG,
           "direct PCM transport; I2S DMA=%ux%u frames (%u-byte runway)",
           (unsigned)channel_config.dma_desc_num,
           (unsigned)channel_config.dma_frame_num,
           (unsigned)(channel_config.dma_desc_num *
                      channel_config.dma_frame_num * PCM_CHANNELS *
                      (PCM_BITS / 8)));
  *result = output;
  return 0;
}

int pcm5102_output_write(const int16_t *samples, size_t sample_count,
                         uint32_t sample_rate, uint32_t channels,
                         void *context) {
  pcm5102_output *output = context;
  if (output == NULL || samples == NULL || sample_rate != PCM_SAMPLE_RATE ||
      channels != PCM_CHANNELS || (sample_count % PCM_CHANNELS) != 0) {
    ESP_LOGE(TAG, "invalid PCM block: samples=%u rate=%u channels=%u",
             (unsigned)sample_count, (unsigned)sample_rate,
             (unsigned)channels);
    return -1;
  }

  const uint8_t *input = (const uint8_t *)samples;
  size_t bytes_left = sample_count * sizeof(*samples);

  /* Fill the DMA ring before starting BCLK/WS.  Starting an empty channel
     guarantees an underrun at the beginning and makes short blocks fragile. */
  if (!output->channel_enabled) {
    while (bytes_left != 0) {
      size_t loaded = 0;
      const esp_err_t preload_rc = i2s_channel_preload_data(
          output->tx, input, bytes_left, &loaded);
      if (preload_rc != ESP_OK) {
        ESP_LOGE(TAG, "I2S preload failed: %s", esp_err_to_name(preload_rc));
        return -1;
      }
      if (loaded == 0)
        break;
      input += loaded;
      bytes_left -= loaded;
      output->preload_bytes += loaded;
      output->i2s_bytes_written += loaded;
    }
    const esp_err_t enable_rc = i2s_channel_enable(output->tx);
    if (enable_rc != ESP_OK) {
      ESP_LOGE(TAG, "I2S enable failed: %s", esp_err_to_name(enable_rc));
      return -1;
    }
    output->channel_enabled = true;
  }

  if (bytes_left != 0 && write_all(output, input, bytes_left) != 0)
    return -1;
  output->pcm_bytes_accepted += sample_count * sizeof(*samples);
  ++output->blocks_written;
  return 0;
}

void pcm5102_output_close(pcm5102_output *output) {
  if (output == NULL)
    return;

  /* Push more silence than the complete DMA queue so every decoded sample is
     physically clocked out before the channel is stopped. */
  if (output->channel_enabled) {
    uint8_t silence[I2S_DRAIN_CHUNK_BYTES] = {0};
    for (unsigned i = 0; i < I2S_DRAIN_CHUNKS; ++i) {
      if (write_all(output, silence,
                    I2S_DRAIN_CHUNK_BYTES) != 0)
        break;
    }
    i2s_channel_disable(output->tx);
    output->channel_enabled = false;
  }
  ESP_LOGI(TAG,
           "playback complete: PCM bytes=%" PRIu64
           " physical I2S bytes=%" PRIu64
           " blocks=%u preload=%u driver-writes=%u write-us=%" PRIu64
           " max-write-us=%u",
           output->pcm_bytes_accepted, output->i2s_bytes_written,
           (unsigned)output->blocks_written, (unsigned)output->preload_bytes,
           (unsigned)output->driver_write_calls, output->write_elapsed_us,
           (unsigned)output->max_write_us);
  i2s_del_channel(output->tx);
  heap_caps_free(output);
}

uint64_t pcm5102_output_bytes(const pcm5102_output *output) {
  return output == NULL ? 0 : output->pcm_bytes_accepted;
}
