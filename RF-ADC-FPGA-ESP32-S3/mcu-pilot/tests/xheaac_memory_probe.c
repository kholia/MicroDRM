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

int main(int argc, char **argv) {
  xhe_decoder decoder = {0};
  const xhe_allocator allocator = {
      .alloc = aligned_allocate, .release = aligned_release, .opaque = NULL};
  xhe_memory_report report = {0};
  const xhe_status status = xhe_decoder_create(&decoder, &allocator, &report);
  printf("status=%d api=%u memtabs=%u persistent=%u scratch=%u input=%u "
         "output=%u total=%u\n",
         status, report.api_bytes, report.memtabs_bytes,
         report.persistent_bytes, report.scratch_bytes, report.input_bytes,
         report.output_bytes, report.total_bytes);
  xhe_decoder_destroy(&decoder);
  if (status != XHE_OK)
    return 1;
  if (argc == 2 && report.total_bytes > strtoul(argv[1], NULL, 0)) {
    fprintf(stderr, "memory budget exceeded\n");
    return 1;
  }
  return argc > 2 ? 2 : 0;
}
