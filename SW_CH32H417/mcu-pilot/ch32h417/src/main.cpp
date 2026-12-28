#include "dream_esp32.h"
#include "dream_ch32_audio_io.h"
#include "dream_ch32_live_usb.h"
#include "dream_ch32_allocator.h"
#include "debug.h"
#include "fdk_ch32_allocator.h"

#include <stddef.h>
#include <stdint.h>

#ifndef DREAM_CH32_RF_TUNE_HZ
#define DREAM_CH32_RF_TUNE_HZ 1000000u
#endif

extern "C" uint8_t __fdk_fast_start[];
extern "C" uint8_t __fdk_fast_end[];
extern "C" uint8_t __fdk_bulk_start[];
extern "C" uint8_t __fdk_bulk_end[];
extern "C" uint8_t __dream_heap_start[];
extern "C" uint8_t __dream_heap_end[];
extern "C" void __libc_init_array(void);
#ifdef DREAM_XHE_CODEC_FFMPEG
extern "C" void dream_ch32_ffmpeg_prepare_tables(void);
#endif

int main(void) {
  dream_ch32_audio_io_stack_watermark_init();
  /* WCH's V5F startup intentionally enters main without running C++ global
     constructors. Make the bounded heap available before invoking them. */
  dream_ch32_allocator_init(__dream_heap_start,
                             static_cast<size_t>(__dream_heap_end -
                                                 __dream_heap_start));
  __libc_init_array();
  SystemAndCoreClockUpdate();
#ifndef DREAM_XHE_CODEC_FFMPEG
  fdk_ch32_allocator_init(__fdk_fast_start,
                          static_cast<size_t>(__fdk_fast_end -
                                              __fdk_fast_start),
                          __fdk_bulk_start,
                          static_cast<size_t>(__fdk_bulk_end -
                                              __fdk_bulk_start));
#else
  /* FFmpeg owns this arena for SBR between acquisition phases. There is no
     FDK decoder in this image, so initializing an FDK pool over it would make
     the FDK validator misinterpret DREAM's acquisition block headers. */
#endif

  dream_ch32_live_usb_init();
#ifdef DREAM_XHE_CODEC_FFMPEG
  dream_ch32_ffmpeg_prepare_tables();
#endif

  constexpr uint32_t kIqSampleRate = 48000;
  const int io_result = dream_ch32_audio_io_init(
      kIqSampleRate, static_cast<uint32_t>(DREAM_CH32_RF_TUNE_HZ));
  if (io_result == 0) {
    dream_esp32_set_pcm_sink(dream_ch32_audio_io_pcm_sink, nullptr);
    dream_esp32_set_status_sink(dream_ch32_audio_io_status_sink, nullptr);
    const uint32_t watchdog_reset_boot =
        RCC_GetFlagStatus(RCC_FLAG_IWDGRST) != RESET ? 1u : 0u;
    RCC_ClearFlag();
    dream_ch32_audio_io_watchdog_start(watchdog_reset_boot);
    for (;;) {
      dream_ch32_live_usb_decoder_started();
      dream_esp32_report report{};
      const int result = dream_esp32_decode_live_s16_profile(
          dream_ch32_audio_io_iq_source, nullptr, kIqSampleRate,
          /* Centered I/Q contains both sidebands. Lower-edge tunes instead
             use DREAM's positive-I/Q input without a second channel filter. */
#if DREAM_CH32_RF_USB_INPUT
          DREAM_IQ_INPUT_USB,
#else
          DREAM_IQ_INPUT_ZERO_IF,
#endif
          0, &report);
      dream_ch32_audio_io_set_decoder_result(result);
      dream_ch32_audio_io_stop();
      /* Publish the failed attempt's per-stage cycle profile before the next
         decode() resets the counters; the lines drain during the retry. */
      dream_ch32_live_usb_request_profile_dump();
      /* decode_live has destroyed the receiver and released its acquisition
         overlay. A lost IQ block requires a fresh receiver, never silently
         joining samples on either side of the gap. */
      if (dream_ch32_audio_io_recover_iq_overrun())
        continue;
      dream_ch32_live_usb_stopped(result);
      break;
    }
  } else {
    dream_ch32_audio_io_set_decoder_result(io_result);
    dream_ch32_live_usb_stopped(io_result);
  }
  for (;;) {
    dream_ch32_live_usb_poll();
    /* Match STM32H743's fault console: keep the watchdog alive while the
       terminal fault is visible and the host can send 'c'. A timed delay is
       required because WFI might never wake when the USB host is idle. */
    IWDG_ReloadCounter();
    Delay_Ms(100);
  }
}
