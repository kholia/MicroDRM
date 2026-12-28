#ifndef XHEAAC_DECODER_H
#define XHEAAC_DECODER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  XHE_MEM_PERSISTENT = 0,
  XHE_MEM_SCRATCH = 1,
  XHE_MEM_INPUT = 2,
  XHE_MEM_OUTPUT = 3,
};

typedef void *(*xhe_alloc_fn)(size_t bytes, size_t alignment,
                              uint32_t memory_type, void *opaque);
typedef void (*xhe_free_fn)(void *ptr, void *opaque);

typedef struct {
  xhe_alloc_fn alloc;
  xhe_free_fn release;
  void *opaque;
} xhe_allocator;

typedef struct {
  uint32_t api_bytes;
  uint32_t memtabs_bytes;
  uint32_t persistent_bytes;
  uint32_t scratch_bytes;
  uint32_t input_bytes;
  uint32_t output_bytes;
  uint32_t total_bytes;
} xhe_memory_report;

typedef enum {
  XHE_OK = 0,
  XHE_BAD_ARGUMENT = -1,
  XHE_NO_MEMORY = -2,
  XHE_API_ERROR = -3,
  XHE_NOT_INITIALIZED = -4,
  XHE_INPUT_TOO_LARGE = -5,
  XHE_UNSUPPORTED_CONFIG = -6,
} xhe_status;

typedef struct {
  void *api;
  void *blocks[8];
  uint32_t block_count;
  uint8_t *input;
  int16_t *output;
  uint32_t input_capacity;
  uint32_t output_capacity;
  uint32_t sample_rate;
  uint32_t channels;
  uint32_t initialized;
  int32_t last_error;
  xhe_allocator allocator;
} xhe_decoder;

/* Allocates libxaac's API/memory tables and reports the exact working set. */
xhe_status xhe_decoder_create(xhe_decoder *decoder,
                              const xhe_allocator *allocator,
                              xhe_memory_report *report);

/* Initializes raw/MP4-style USAC using a complete AudioSpecificConfig. */
xhe_status xhe_decoder_configure(xhe_decoder *decoder, const uint8_t *config,
                                 size_t config_bytes);

/* Converts the compact DRM xHE-AAC Static Config to an MPEG USAC ASC and
 * initializes the decoder. This is the format carried after the first two
 * bytes of an SDC type-9 audio descriptor. */
xhe_status xhe_decoder_configure_drm(xhe_decoder *decoder,
                                     uint32_t sample_rate,
                                     uint32_t channels,
                                     const uint8_t *static_config,
                                     size_t static_config_bytes);

/* Decodes one complete USAC access unit into libxaac's interleaved PCM buffer. */
xhe_status xhe_decoder_decode(xhe_decoder *decoder, const uint8_t *access_unit,
                              size_t access_unit_bytes, const int16_t **pcm,
                              size_t *pcm_samples, uint32_t *sample_rate,
                              uint32_t *channels);

/* Returns the most recent raw IA_ERRORCODE from libxaac. */
int32_t xhe_decoder_last_error(const xhe_decoder *decoder);

void xhe_decoder_destroy(xhe_decoder *decoder);

#ifdef __cplusplus
}
#endif

#endif
