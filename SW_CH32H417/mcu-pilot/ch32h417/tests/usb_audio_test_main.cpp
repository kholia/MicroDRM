// Hardware USB transport proof; this image does not decode broadcast audio.
#include "dream_ch32_audio_io.h"
#include "dream_ch32_allocator.h"
#include "dream_ch32_live_usb.h"
#include "debug.h"
#include "ch32h417_iwdg.h"
extern "C" uint8_t __dream_heap_start[], __dream_heap_end[];
extern "C" void __libc_init_array(void);

int main() {
  dream_ch32_audio_io_stack_watermark_init();
  dream_ch32_allocator_init(__dream_heap_start,
      size_t(__dream_heap_end - __dream_heap_start));
  __libc_init_array();
  SystemAndCoreClockUpdate();
  dream_ch32_live_usb_init();
  int result = dream_ch32_audio_io_init(48000, 778000);
  int16_t iq[960];
  int16_t pcm[640];
  for (unsigned i = 0; i < 320; ++i) {
    const int phase = i % 32;
    const int16_t sample = int16_t(((phase < 16 ? phase : 31 - phase) - 8) * 1000);
    pcm[2 * i] = sample;
    pcm[2 * i + 1] = -sample;
  }
  uint32_t blocks = 0;
  while (result == 0) {
    result = dream_ch32_audio_io_iq_source(iq, 960, nullptr);
    if (result != 0) break;
    dream_ch32_live_usb_audio(pcm, 640, 32000, 2);
    if (++blocks % 100 == 0) {
      dream_ch32_audio_io_telemetry snapshot{};
      dream_ch32_audio_io_get_telemetry(&snapshot);
      snapshot.sequence = blocks / 100;
      dream_ch32_audio_io_publish(&snapshot);
    }
    IWDG_ReloadCounter();
  }
  dream_ch32_live_usb_stopped(result);
  for (;;) {
    dream_ch32_live_usb_poll();
    IWDG_ReloadCounter();
  }
}
