#include "aacdecoder_lib.h"
#include "debug.h"
#include "fdk_ch32_allocator.h"
#include "fdk_ch32_decoder.h"

#include <stdint.h>
#include <stdio.h>

extern "C" uint8_t __fdk_fast_start[];
extern "C" uint8_t __fdk_fast_end[];
extern "C" uint8_t __fdk_bulk_start[];
extern "C" uint8_t __fdk_bulk_end[];

int main(void) {
  SystemAndCoreClockUpdate();
  Delay_Init();
  USART_Printf_Init(115200);

  fdk_ch32_allocator_init(__fdk_fast_start,
                          (size_t)(__fdk_fast_end - __fdk_fast_start),
                          __fdk_bulk_start,
                          (size_t)(__fdk_bulk_end - __fdk_bulk_start));
  fdk_ch32_decoder decoder{};
  const int status = fdk_ch32_decoder_open(&decoder, TT_DRM, 3);
  fdk_ch32_allocator_stats stats{};
  fdk_ch32_allocator_get_stats(&stats);
  printf("CH32H417 V5F FDK xHE-AAC: open=%d clock=%lu arena=%lu "
         "used=%lu peak=%lu largest=%lu failures=%lu\r\n",
         status, (unsigned long)SystemCoreClock,
         (unsigned long)stats.capacity_bytes,
         (unsigned long)stats.current_bytes, (unsigned long)stats.peak_bytes,
         (unsigned long)stats.largest_free_block,
         (unsigned long)stats.failed_allocations);

  /* Integration boundary: provide one aligned 8192-int16 PCM workspace,
     configure with the complete DRM type-9 bytes, then submit one complete
     USAC access unit at a time through fdk_ch32_decoder_decode(). The first
     4096 samples hold output; FDK uses the full allocation as Core5 scratch. */
  for (;;) {
  }
}
