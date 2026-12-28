#ifndef FDK_CH32_DECODER_H
#define FDK_CH32_DECODER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  void *handle;
} fdk_ch32_decoder;

typedef struct {
  uint32_t sample_rate;
  uint32_t channels;
  uint32_t samples_per_channel;
  uint32_t bytes_consumed;
} fdk_ch32_frame_info;

enum {
  FDK_CH32_OK = 0,
  FDK_CH32_BAD_ARGUMENT = -1,
  FDK_CH32_OUT_OF_MEMORY = -2,
  FDK_CH32_CONFIG_ERROR = -3,
  FDK_CH32_INPUT_ERROR = -4,
  FDK_CH32_DECODE_ERROR = -5,
  FDK_CH32_OUTPUT_TOO_SMALL = -6
};

/* transport_type is an FDK TRANSPORT_TYPE value (TT_DRM for DRM xHE-AAC). */
int fdk_ch32_decoder_open(fdk_ch32_decoder *decoder, int transport_type,
                          unsigned transport_layers);
/* The aligned workspace is also the PCM output buffer. It must contain at
   least 8192 int16_t elements for the stereo/2048-sample CH32 profile. */
int fdk_ch32_decoder_set_pcm_workspace(fdk_ch32_decoder *decoder,
                                       int16_t *pcm,
                                       size_t pcm_capacity_samples);
int fdk_ch32_decoder_configure(fdk_ch32_decoder *decoder,
                               const uint8_t *config, size_t config_bytes);
int fdk_ch32_decoder_decode(fdk_ch32_decoder *decoder, const uint8_t *access_unit,
                            size_t access_unit_bytes, int16_t *pcm,
                            size_t pcm_capacity_samples,
                            fdk_ch32_frame_info *frame);
void fdk_ch32_decoder_close(fdk_ch32_decoder *decoder);

#ifdef __cplusplus
}
#endif

#endif
