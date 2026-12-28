#include "fdk_ch32_decoder.h"

#include "aacdecoder_lib.h"

#include <limits.h>

extern "C" int fdk_ch32_decoder_open(fdk_ch32_decoder *decoder,
                                      int transport_type,
                                      unsigned transport_layers) {
  if (decoder == nullptr || decoder->handle != nullptr ||
      transport_layers == 0)
    return FDK_CH32_BAD_ARGUMENT;
  decoder->handle = aacDecoder_Open(static_cast<TRANSPORT_TYPE>(transport_type),
                                    transport_layers);
  if (decoder->handle == nullptr)
    return FDK_CH32_OUT_OF_MEMORY;
  const AAC_DECODER_ERROR error = aacDecoder_SetParam(
      static_cast<HANDLE_AACDECODER>(decoder->handle),
      AAC_PCM_MAX_OUTPUT_CHANNELS, 2);
  if (error != AAC_DEC_OK) {
    aacDecoder_Close(static_cast<HANDLE_AACDECODER>(decoder->handle));
    decoder->handle = nullptr;
    return FDK_CH32_CONFIG_ERROR;
  }
  return FDK_CH32_OK;
}

extern "C" int fdk_ch32_decoder_configure(fdk_ch32_decoder *decoder,
                                           const uint8_t *config,
                                           size_t config_bytes) {
  if (decoder == nullptr || decoder->handle == nullptr || config == nullptr ||
      config_bytes == 0 || config_bytes > UINT_MAX)
    return FDK_CH32_BAD_ARGUMENT;
  UCHAR *bytes = const_cast<UCHAR *>(config);
  UINT length = static_cast<UINT>(config_bytes);
  const AAC_DECODER_ERROR error = aacDecoder_ConfigRaw(
      static_cast<HANDLE_AACDECODER>(decoder->handle), &bytes, &length);
  return error == AAC_DEC_OK ? FDK_CH32_OK : FDK_CH32_CONFIG_ERROR;
}

extern "C" int fdk_ch32_decoder_set_pcm_workspace(
    fdk_ch32_decoder *decoder, int16_t *pcm, size_t pcm_capacity_samples) {
  if (decoder == nullptr || decoder->handle == nullptr || pcm == nullptr ||
      pcm_capacity_samples > UINT_MAX / sizeof(*pcm))
    return FDK_CH32_BAD_ARGUMENT;
  const AAC_DECODER_ERROR error = aacDecoder_SetExternalWorkBufferCore5(
      static_cast<HANDLE_AACDECODER>(decoder->handle), pcm,
      static_cast<UINT>(pcm_capacity_samples * sizeof(*pcm)));
  return error == AAC_DEC_OK ? FDK_CH32_OK : FDK_CH32_OUTPUT_TOO_SMALL;
}

extern "C" int fdk_ch32_decoder_decode(
    fdk_ch32_decoder *decoder, const uint8_t *access_unit,
    size_t access_unit_bytes, int16_t *pcm, size_t pcm_capacity_samples,
    fdk_ch32_frame_info *frame) {
  if (decoder == nullptr || decoder->handle == nullptr ||
      access_unit == nullptr || access_unit_bytes == 0 ||
      access_unit_bytes > UINT_MAX || pcm == nullptr ||
      pcm_capacity_samples > INT_MAX)
    return FDK_CH32_BAD_ARGUMENT;

  auto handle = static_cast<HANDLE_AACDECODER>(decoder->handle);
  UCHAR *input = const_cast<UCHAR *>(access_unit);
  UINT buffer_size = static_cast<UINT>(access_unit_bytes);
  UINT valid = buffer_size;
  AAC_DECODER_ERROR error =
      aacDecoder_Fill(handle, &input, &buffer_size, &valid);
  if (error != AAC_DEC_OK || valid != 0)
    return FDK_CH32_INPUT_ERROR;

  error = aacDecoder_DecodeFrame(handle, reinterpret_cast<INT_PCM *>(pcm),
                                 static_cast<INT>(pcm_capacity_samples), 0);
  if (error == AAC_DEC_OUTPUT_BUFFER_TOO_SMALL)
    return FDK_CH32_OUTPUT_TOO_SMALL;
  if (error != AAC_DEC_OK)
    return FDK_CH32_DECODE_ERROR;

  CStreamInfo *info = aacDecoder_GetStreamInfo(handle);
  if (info == nullptr || info->sampleRate <= 0 || info->numChannels <= 0 ||
      info->frameSize <= 0)
    return FDK_CH32_DECODE_ERROR;
  if (frame != nullptr) {
    frame->sample_rate = static_cast<uint32_t>(info->sampleRate);
    frame->channels = static_cast<uint32_t>(info->numChannels);
    frame->samples_per_channel = static_cast<uint32_t>(info->frameSize);
    frame->bytes_consumed = static_cast<uint32_t>(access_unit_bytes);
  }
  return FDK_CH32_OK;
}

extern "C" void fdk_ch32_decoder_close(fdk_ch32_decoder *decoder) {
  if (decoder == nullptr || decoder->handle == nullptr)
    return;
  aacDecoder_Close(static_cast<HANDLE_AACDECODER>(decoder->handle));
  decoder->handle = nullptr;
}
