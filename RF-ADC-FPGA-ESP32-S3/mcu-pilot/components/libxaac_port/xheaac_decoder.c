#include "xheaac_decoder.h"

#include <string.h>

#include "ixheaac_type_def.h"
#include "ixheaacd_aac_config.h"
#include "ixheaacd_apicmd_standards.h"
#include "ixheaacd_error_standards.h"
#include "ixheaacd_memory_standards.h"

IA_ERRORCODE ixheaacd_dec_api(pVOID object, WORD32 command, WORD32 index,
                              pVOID value);

#ifndef DREAM_XHE_MAX_CHANNELS
#define DREAM_XHE_MAX_CHANNELS 2
#endif
#ifndef DREAM_XHE_ERROR_CONCEALMENT
#define DREAM_XHE_ERROR_CONCEALMENT 1
#endif

#define DRM_ASC_MAX_BYTES 256

typedef struct {
  const uint8_t *data;
  size_t bits;
  size_t position;
} bit_reader;

typedef struct {
  uint8_t *data;
  size_t bits;
  size_t capacity_bits;
} bit_writer;

static int read_bits(bit_reader *reader, unsigned count, uint32_t *value) {
  if (count > 32 || reader->position + count > reader->bits)
    return 0;
  uint32_t result = 0;
  for (unsigned i = 0; i < count; ++i) {
    const size_t bit = reader->position++;
    result = (result << 1) |
             ((reader->data[bit >> 3] >> (7 - (bit & 7))) & 1u);
  }
  *value = result;
  return 1;
}

static int write_bits(bit_writer *writer, uint32_t value, unsigned count) {
  if (count > 32 || writer->bits + count > writer->capacity_bits)
    return 0;
  for (unsigned i = 0; i < count; ++i) {
    const unsigned shift = count - i - 1;
    const size_t bit = writer->bits++;
    if ((value >> shift) & 1u)
      writer->data[bit >> 3] |= (uint8_t)(1u << (7 - (bit & 7)));
  }
  return 1;
}

static int copy_bits(bit_writer *writer, const bit_reader *source,
                     size_t start, size_t end) {
  if (start > end || end > source->bits)
    return 0;
  for (size_t bit = start; bit < end; ++bit) {
    const uint32_t value =
        (source->data[bit >> 3] >> (7 - (bit & 7))) & 1u;
    if (!write_bits(writer, value, 1))
      return 0;
  }
  return 1;
}

static int read_escape(bit_reader *reader, unsigned first_bits,
                       unsigned second_bits, unsigned third_bits,
                       uint32_t *value) {
  uint32_t first = 0;
  if (!read_bits(reader, first_bits, &first))
    return 0;
  *value = first;
  const uint32_t first_max = (1u << first_bits) - 1u;
  if (first != first_max)
    return 1;
  uint32_t second = 0;
  if (!read_bits(reader, second_bits, &second))
    return 0;
  *value += second;
  if (third_bits != 0 && second == ((1u << second_bits) - 1u)) {
    uint32_t third = 0;
    if (!read_bits(reader, third_bits, &third))
      return 0;
    *value += third;
  }
  return 1;
}

static int write_escape(bit_writer *writer, uint32_t value,
                        unsigned first_bits, unsigned second_bits,
                        unsigned third_bits) {
  const uint32_t first_max = (1u << first_bits) - 1u;
  if (value < first_max)
    return write_bits(writer, value, first_bits);
  if (!write_bits(writer, first_max, first_bits))
    return 0;
  value -= first_max;
  const uint32_t second_max = (1u << second_bits) - 1u;
  if (value < second_max)
    return write_bits(writer, value, second_bits);
  if (third_bits == 0 ||
      !write_bits(writer, second_max, second_bits))
    return 0;
  value -= second_max;
  return value < (1u << third_bits) &&
         write_bits(writer, value, third_bits);
}

static int skip_sbr_config(bit_reader *reader) {
  uint32_t extra1 = 0, extra2 = 0, ignored = 0;
  return read_bits(reader, 3, &ignored) &&
         read_bits(reader, 4, &ignored) &&
         read_bits(reader, 4, &ignored) &&
         read_bits(reader, 1, &extra1) &&
         read_bits(reader, 1, &extra2) &&
         (!extra1 || read_bits(reader, 5, &ignored)) &&
         (!extra2 || read_bits(reader, 6, &ignored));
}

static int sampling_index(uint32_t sample_rate, const uint32_t *table,
                          size_t entries) {
  for (size_t i = 0; i < entries; ++i) {
    if (table[i] == sample_rate)
      return (int)i;
  }
  return -1;
}

static xhe_status make_drm_asc(uint32_t sample_rate, uint32_t channels,
                               const uint8_t *config, size_t config_bytes,
                               uint8_t *asc, size_t asc_capacity,
                               size_t *asc_bytes) {
  static const uint32_t mpeg_rates[] = {
      96000, 88200, 64000, 48000, 44100, 32000, 24000,
      22050, 16000, 12000, 11025, 8000, 7350};
  static const uint32_t usac_rates[] = {
      96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
      16000, 12000, 11025, 8000, 7350, 0, 0, 57600, 51200, 40000,
      38400, 34150, 28800, 25600, 20000, 19200, 17075, 14400,
      12800, 9600};
  if (config == NULL || config_bytes == 0 || asc == NULL ||
      asc_bytes == NULL || (channels != 1 && channels != 2) ||
      sample_rate == 0 || sample_rate > 0xffffffu)
    return XHE_BAD_ARGUMENT;

  bit_reader reader = {config, config_bytes * 8, 0};
  uint32_t core_drm = 0, noise_filling = 0;
  if (!read_bits(&reader, 2, &core_drm) ||
      !read_bits(&reader, 1, &noise_filling))
    return XHE_UNSUPPORTED_CONFIG;
  (void)noise_filling;
  const uint32_t core_index = core_drm + 1;
  if (core_index > 4 ||
      (core_index > 1 && !skip_sbr_config(&reader)))
    return XHE_UNSUPPORTED_CONFIG;

  if (channels == 2) {
    uint32_t stereo_index = 0;
    if (core_index > 1 && !read_bits(&reader, 2, &stereo_index))
      return XHE_UNSUPPORTED_CONFIG;
    /* DRM compacts MPS212 fields differently from ISO USAC. The 8 MiB pilot
     * intentionally excludes MPS, so reject parametric stereo explicitly. */
    if (stereo_index != 0)
      return XHE_UNSUPPORTED_CONFIG;
  }
  const size_t primary_end = reader.position;

  uint32_t ext_elements = 0;
  if (!read_escape(&reader, 2, 4, 8, &ext_elements) || ext_elements > 14)
    return XHE_UNSUPPORTED_CONFIG;
  size_t ext_start[15], ext_end[15];
  for (uint32_t i = 0; i < ext_elements; ++i) {
    uint32_t type = 0, length = 0, has_default_length = 0, ignored = 0;
    ext_start[i] = reader.position;
    if (!read_escape(&reader, 4, 8, 16, &type) ||
        !read_escape(&reader, 4, 8, 16, &length) ||
        !read_bits(&reader, 1, &has_default_length) ||
        (has_default_length && !read_escape(&reader, 8, 16, 0, &ignored)) ||
        !read_bits(&reader, 1, &ignored) ||
        length > (reader.bits - reader.position) / 8)
      return XHE_UNSUPPORTED_CONFIG;
    reader.position += (size_t)length * 8;
    ext_end[i] = reader.position;
  }
  uint32_t drm_config_extension = 0;
  if (!read_bits(&reader, 1, &drm_config_extension) || drm_config_extension)
    return XHE_UNSUPPORTED_CONFIG;

  memset(asc, 0, asc_capacity);
  bit_writer writer = {asc, 0, asc_capacity * 8};
  const int mpeg_index = sampling_index(
      sample_rate, mpeg_rates, sizeof(mpeg_rates) / sizeof(mpeg_rates[0]));
  const int usac_index = sampling_index(
      sample_rate, usac_rates, sizeof(usac_rates) / sizeof(usac_rates[0]));

  /* MPEG-4 AudioSpecificConfig: extended AOT 42 (USAC), sample rate and
   * channel configuration. */
  if (!write_bits(&writer, 31, 5) || !write_bits(&writer, 10, 6) ||
      !write_bits(&writer, mpeg_index >= 0 ? (uint32_t)mpeg_index : 15, 4) ||
      (mpeg_index < 0 && !write_bits(&writer, sample_rate, 24)) ||
      !write_bits(&writer, channels, 4) ||
      /* UsacConfig */
      !write_bits(&writer, usac_index >= 0 ? (uint32_t)usac_index : 31, 5) ||
      (usac_index < 0 && !write_bits(&writer, sample_rate, 24)) ||
      !write_bits(&writer, core_index, 3) ||
      !write_bits(&writer, channels, 5) ||
      !write_escape(&writer, ext_elements, 4, 8, 16) ||
      !write_bits(&writer, channels == 1 ? 0 : 1, 2) ||
      !write_bits(&writer, 0, 1) || /* tw_mdct is fixed off in DRM */
      !copy_bits(&writer, &reader, 2, primary_end))
    return XHE_INPUT_TOO_LARGE;

  for (uint32_t i = 0; i < ext_elements; ++i) {
    if (!write_bits(&writer, 3, 2) ||
        !copy_bits(&writer, &reader, ext_start[i], ext_end[i]))
      return XHE_INPUT_TOO_LARGE;
  }
  if (!write_bits(&writer, 0, 1)) /* standard config extension absent */
    return XHE_INPUT_TOO_LARGE;
  *asc_bytes = (writer.bits + 7) / 8;
  return XHE_OK;
}

static int fatal(IA_ERRORCODE code) {
  return ((uint32_t)code & (uint32_t)IA_FATAL_ERROR) != 0;
}

static void *allocate_block(xhe_decoder *decoder, size_t bytes,
                            size_t alignment, uint32_t type) {
  if (decoder->block_count >= 8 || alignment == 0)
    return NULL;
  void *ptr = decoder->allocator.alloc(bytes, alignment, type,
                                        decoder->allocator.opaque);
  if (ptr != NULL)
    decoder->blocks[decoder->block_count++] = ptr;
  return ptr;
}

static xhe_status set_u32(xhe_decoder *decoder, WORD32 parameter,
                          UWORD32 value) {
  const IA_ERRORCODE code = ixheaacd_dec_api(
      decoder->api, IA_API_CMD_SET_CONFIG_PARAM, parameter, &value);
  return fatal(code) ? XHE_API_ERROR : XHE_OK;
}

xhe_status xhe_decoder_create(xhe_decoder *decoder,
                              const xhe_allocator *allocator,
                              xhe_memory_report *report) {
  if (decoder == NULL || allocator == NULL || allocator->alloc == NULL ||
      allocator->release == NULL)
    return XHE_BAD_ARGUMENT;

  memset(decoder, 0, sizeof(*decoder));
  if (report != NULL)
    memset(report, 0, sizeof(*report));
  decoder->allocator = *allocator;

  UWORD32 api_bytes = 0;
  IA_ERRORCODE code = ixheaacd_dec_api(NULL, IA_API_CMD_GET_API_SIZE, 0,
                                       &api_bytes);
  if (fatal(code))
    return XHE_API_ERROR;
  decoder->api = allocate_block(decoder, api_bytes, 4, XHE_MEM_PERSISTENT);
  if (decoder->api == NULL)
    goto no_memory;
  if (report != NULL) {
    report->api_bytes = api_bytes;
    report->total_bytes += api_bytes;
  }

  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_INIT,
                          IA_CMD_TYPE_INIT_API_PRE_CONFIG_PARAMS, NULL);
  if (fatal(code))
    goto api_error;
  if (set_u32(decoder, IA_XHEAAC_DEC_CONFIG_PARAM_PCM_WDSZ, 16) != XHE_OK ||
      set_u32(decoder, IA_XHEAAC_DEC_CONFIG_PARAM_MP4FLAG, 1) != XHE_OK ||
      set_u32(decoder, IA_XHEAAC_DEC_CONFIG_PARAM_MAX_CHANNEL,
              DREAM_XHE_MAX_CHANNELS) != XHE_OK ||
      set_u32(decoder, IA_XHEAAC_DEC_CONFIG_ERROR_CONCEALMENT,
              DREAM_XHE_ERROR_CONCEALMENT) != XHE_OK)
    goto api_error;

  UWORD32 memtabs_bytes = 0;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_MEMTABS_SIZE, 0,
                          &memtabs_bytes);
  if (fatal(code))
    goto api_error;
  void *memtabs = allocate_block(decoder, memtabs_bytes, 4, XHE_MEM_PERSISTENT);
  if (memtabs == NULL)
    goto no_memory;
  if (report != NULL) {
    report->memtabs_bytes = memtabs_bytes;
    report->total_bytes += memtabs_bytes;
  }
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_SET_MEMTABS_PTR, 0, memtabs);
  if (fatal(code))
    goto api_error;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_INIT,
                          IA_CMD_TYPE_INIT_API_POST_CONFIG_PARAMS, NULL);
  if (fatal(code))
    goto api_error;

  UWORD32 count = 0;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_N_MEMTABS, 0, &count);
  if (fatal(code) || count > 6)
    goto api_error;

  for (UWORD32 i = 0; i < count; ++i) {
    UWORD32 bytes = 0, alignment = 0, type = 0;
    if (fatal(ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_MEM_INFO_SIZE, i,
                               &bytes)) ||
        fatal(ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_MEM_INFO_ALIGNMENT,
                               i, &alignment)) ||
        fatal(ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_MEM_INFO_TYPE, i,
                               &type)))
      goto api_error;
    void *ptr = allocate_block(decoder, bytes, alignment, type);
    if (ptr == NULL)
      goto no_memory;
    if (fatal(ixheaacd_dec_api(decoder->api, IA_API_CMD_SET_MEM_PTR, i, ptr)))
      goto api_error;

    if (type == IA_MEMTYPE_INPUT) {
      decoder->input = ptr;
      decoder->input_capacity = bytes;
    } else if (type == IA_MEMTYPE_OUTPUT) {
      decoder->output = ptr;
      decoder->output_capacity = bytes;
    }
    if (report != NULL) {
      if (type == IA_MEMTYPE_PERSIST)
        report->persistent_bytes += bytes;
      else if (type == IA_MEMTYPE_SCRATCH)
        report->scratch_bytes += bytes;
      else if (type == IA_MEMTYPE_INPUT)
        report->input_bytes += bytes;
      else if (type == IA_MEMTYPE_OUTPUT)
        report->output_bytes += bytes;
      report->total_bytes += bytes;
    }
  }
  if (decoder->input == NULL || decoder->output == NULL)
    goto api_error;
  return XHE_OK;

no_memory:
  xhe_decoder_destroy(decoder);
  return XHE_NO_MEMORY;
api_error:
  xhe_decoder_destroy(decoder);
  return XHE_API_ERROR;
}

xhe_status xhe_decoder_configure(xhe_decoder *decoder, const uint8_t *config,
                                 size_t config_bytes) {
  if (decoder == NULL || config == NULL || config_bytes == 0)
    return XHE_BAD_ARGUMENT;
  if (config_bytes > decoder->input_capacity)
    return XHE_INPUT_TOO_LARGE;
  memcpy(decoder->input, config, config_bytes);
  UWORD32 bytes = (UWORD32)config_bytes;
  IA_ERRORCODE code = ixheaacd_dec_api(decoder->api,
                                       IA_API_CMD_SET_INPUT_BYTES, 0, &bytes);
  if (fatal(code))
    return XHE_API_ERROR;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_INIT,
                          IA_CMD_TYPE_INIT_PROCESS, NULL);
  if (fatal(code))
    return XHE_API_ERROR;
  UWORD32 done = 0;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_INIT,
                          IA_CMD_TYPE_INIT_DONE_QUERY, &done);
  if (fatal(code) || done == 0)
    return XHE_API_ERROR;
  decoder->initialized = 1;
  return XHE_OK;
}

xhe_status xhe_decoder_configure_drm(xhe_decoder *decoder,
                                     uint32_t sample_rate,
                                     uint32_t channels,
                                     const uint8_t *static_config,
                                     size_t static_config_bytes) {
  uint8_t asc[DRM_ASC_MAX_BYTES];
  size_t asc_bytes = 0;
  const xhe_status status = make_drm_asc(
      sample_rate, channels, static_config, static_config_bytes,
      asc, sizeof(asc), &asc_bytes);
  if (status != XHE_OK)
    return status;
  return xhe_decoder_configure(decoder, asc, asc_bytes);
}

xhe_status xhe_decoder_decode(xhe_decoder *decoder, const uint8_t *access_unit,
                              size_t access_unit_bytes, const int16_t **pcm,
                              size_t *pcm_samples, uint32_t *sample_rate,
                              uint32_t *channels) {
  if (decoder == NULL || access_unit == NULL || pcm == NULL ||
      pcm_samples == NULL || sample_rate == NULL || channels == NULL)
    return XHE_BAD_ARGUMENT;
  if (!decoder->initialized)
    return XHE_NOT_INITIALIZED;
  if (access_unit_bytes > decoder->input_capacity)
    return XHE_INPUT_TOO_LARGE;
  decoder->last_error = 0;

  memcpy(decoder->input, access_unit, access_unit_bytes);
  UWORD32 bytes = (UWORD32)access_unit_bytes;
  IA_ERRORCODE code = ixheaacd_dec_api(decoder->api,
                                       IA_API_CMD_SET_INPUT_BYTES, 0, &bytes);
  decoder->last_error = code;
  if (fatal(code))
    return XHE_API_ERROR;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_EXECUTE,
                          IA_CMD_TYPE_DO_EXECUTE, NULL);
  decoder->last_error = code;
  if (fatal(code))
    return XHE_API_ERROR;

  UWORD32 output_bytes = 0;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_OUTPUT_BYTES, 0,
                          &output_bytes);
  decoder->last_error = code;
  if (fatal(code))
    return XHE_API_ERROR;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_CONFIG_PARAM,
                          IA_XHEAAC_DEC_CONFIG_PARAM_SAMP_FREQ,
                          &decoder->sample_rate);
  decoder->last_error = code;
  if (fatal(code))
    return XHE_API_ERROR;
  code = ixheaacd_dec_api(decoder->api, IA_API_CMD_GET_CONFIG_PARAM,
                          IA_XHEAAC_DEC_CONFIG_PARAM_NUM_CHANNELS,
                          &decoder->channels);
  decoder->last_error = code;
  if (fatal(code))
    return XHE_API_ERROR;
  if (output_bytes > decoder->output_capacity)
    return XHE_API_ERROR;
  *pcm = decoder->output;
  *pcm_samples = output_bytes / sizeof(int16_t);
  *sample_rate = decoder->sample_rate;
  *channels = decoder->channels;
  return XHE_OK;
}

int32_t xhe_decoder_last_error(const xhe_decoder *decoder) {
  return decoder == NULL ? 0 : decoder->last_error;
}

void xhe_decoder_destroy(xhe_decoder *decoder) {
  if (decoder == NULL || decoder->allocator.release == NULL)
    return;
  while (decoder->block_count != 0) {
    void *ptr = decoder->blocks[--decoder->block_count];
    decoder->allocator.release(ptr, decoder->allocator.opaque);
  }
  memset(decoder, 0, sizeof(*decoder));
}
