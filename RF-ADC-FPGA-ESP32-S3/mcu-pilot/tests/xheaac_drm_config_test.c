#define _POSIX_C_SOURCE 200809L

#include "xheaac_decoder.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void *aligned_allocate(size_t bytes, size_t alignment,
                              uint32_t memory_type, void *opaque) {
  (void)memory_type;
  (void)opaque;
  void *ptr = NULL;
  if (alignment < sizeof(void *))
    alignment = sizeof(void *);
  return posix_memalign(&ptr, alignment, bytes) == 0 ? ptr : NULL;
}

static void aligned_release(void *ptr, void *opaque) {
  (void)opaque;
  free(ptr);
}

int main(void) {
  /* SDC type-9 xHE-AAC Static Config observed on the 778 kHz service:
   * 32 kHz, mono, coreSbrFrameLengthIndexDrm 3, one fill extension. */
  static const uint8_t drm_config[] = {0xe3, 0x2a, 0xea, 0x00, 0x00};
  const xhe_allocator allocator = {
      .alloc = aligned_allocate, .release = aligned_release, .opaque = NULL};
  xhe_decoder decoder = {0};
  xhe_memory_report memory = {0};
  xhe_status status = xhe_decoder_create(&decoder, &allocator, &memory);
  if (status == XHE_OK)
    status = xhe_decoder_configure_drm(&decoder, 32000, 1, drm_config,
                                       sizeof(drm_config));
  printf("drm_config_status=%d memory_bytes=%u\n", status,
         memory.total_bytes);
  xhe_decoder_destroy(&decoder);
  return status == XHE_OK ? 0 : 1;
}
