#include "dream_esp32.h"
#include "dream_ch32_audio_io.h"
#include <cassert>
#include <cstdio>

int firmware_main();
namespace {
struct Idle {};
int init_result, init_calls, starts, decodes, stops, recover_calls, stopped;
int watchdog_starts, watchdog_feeds, heap_inits, polls, retries;
bool capture_stopped;
}

extern "C" {
uint8_t __dream_heap_start[1];
uint8_t __dream_heap_end[1];
void __libc_init_array() {}
void dream_ch32_allocator_init(void *, size_t) { ++heap_inits; }
void dream_ch32_audio_io_stack_watermark_init() {}
void dream_ch32_live_usb_init() {}
void dream_ch32_live_usb_poll() { ++polls; }
void dream_ch32_live_usb_decoder_started() { ++starts; }
void dream_ch32_live_usb_request_profile_dump() {}
void dream_ch32_live_usb_stopped(int result) {
  assert(result == (init_result ? init_result : -3));
  ++stopped;
}
int dream_ch32_audio_io_init(uint32_t rate, uint32_t tune) {
  assert(rate == 48000 && tune == 1000000);
  ++init_calls;
  return init_result;
}
void dream_esp32_set_pcm_sink(dream_esp32_pcm_sink_fn, void *) {}
void dream_esp32_set_status_sink(dream_esp32_status_sink_fn, void *) {}
void dream_ch32_audio_io_watchdog_start(uint32_t boot) {
  assert(boot == 1);
  ++watchdog_starts;
}
int dream_esp32_decode_live_s16_profile(dream_esp32_iq_source_fn, void *,
    uint32_t rate, dream_esp32_iq_input_mode mode, int filter,
    dream_esp32_report *) {
  assert(rate == 48000 && starts == decodes + 1);
  assert(mode == DREAM_IQ_INPUT_ZERO_IF && filter == 0);
  capture_stopped = false;
  ++decodes;
  return -3;
}
void dream_ch32_audio_io_set_decoder_result(int) {}
void dream_ch32_audio_io_stop() { capture_stopped = true; ++stops; }
int dream_ch32_audio_io_recover_iq_overrun() {
  assert(capture_stopped); // Never reset IO while the decoder still runs.
  ++recover_calls;
  return recover_calls <= retries;
}
int dream_ch32_audio_io_iq_source(int16_t *, size_t, void *) { return 0; }
int dream_ch32_audio_io_pcm_sink(const int16_t *, size_t, uint32_t,
                                uint32_t, void *) { return 0; }
void dream_ch32_audio_io_status_sink(const dream_esp32_status *, void *) {}
}
void SystemAndCoreClockUpdate() {}
int RCC_GetFlagStatus(int) { return 1; }
void RCC_ClearFlag() {}
void ch32_test_idle() { throw Idle{}; }
void IWDG_ReloadCounter() { ++watchdog_feeds; }
void Delay_Ms(uint32_t ms) { assert(ms == 100); throw Idle{}; }

int main() {
  for (int scenario = 0; scenario < 3; ++scenario) {
    init_result = scenario == 2 ? -5 : 0;
    retries = scenario == 0 ? 3 : 0;
    init_calls = starts = decodes = stops = recover_calls = stopped = 0;
    watchdog_starts = watchdog_feeds = heap_inits = polls = 0;
    capture_stopped = false;
    try { firmware_main(); assert(false); } catch (const Idle &) {}
    assert(heap_inits == 1 && init_calls == 1 && polls == 1 && stopped == 1);
    assert(decodes == (init_result ? 0 : retries + 1));
    assert(stops == decodes && recover_calls == decodes && starts == decodes);
    assert(watchdog_starts == (init_result ? 0 : 1));
    assert(watchdog_feeds == 1);
  }
  std::puts("main restart flow: recoverable retries, fatal stop, init failure PASS");
}
