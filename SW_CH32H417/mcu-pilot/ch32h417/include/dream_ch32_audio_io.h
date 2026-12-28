#ifndef DREAM_CH32_AUDIO_IO_H
#define DREAM_CH32_AUDIO_IO_H

#include "dream_esp32.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  DREAM_CH32_IO_FAULT_CLOCK = 1u << 0,
  DREAM_CH32_IO_FAULT_ADC_DMA = 1u << 1,
  DREAM_CH32_IO_FAULT_ADC_OVERRUN = 1u << 2,
  DREAM_CH32_IO_FAULT_PCM_FORMAT = 1u << 3,
  DREAM_CH32_IO_FAULT_PCM_DMA = 1u << 4,
  DREAM_CH32_IO_FAULT_PCM_UNDERRUN = 1u << 5,
  DREAM_CH32_IO_FAULT_DDC_DEADLINE = 1u << 6,
  DREAM_CH32_IO_FAULT_IQ_OVERRUN = 1u << 7,
  DREAM_CH32_IO_FAULT_HEAP_CORRUPTION = 1u << 8,
  DREAM_CH32_IO_FAULT_STACK_LOW = 1u << 9,
};
/* A USB diagnostic may wait briefly only while the RF input has runway. */
int dream_ch32_audio_io_usb_audio_ready(void);
uint32_t dream_ch32_audio_io_pcm_sample_rate(void);

/* Compact, allocation-free telemetry.  Counters advance modulo 2^32 and fault
   bits are latched within one capture attempt; consumers must use unsigned
   subtraction for deltas within that attempt. iq_restarts marks a new attempt. A
   debugger, a board-specific UART hook, or the main loop may snapshot them
   without touching either DMA buffer. */
typedef struct {
  uint32_t sequence;
  uint32_t fault_flags;
  uint32_t first_fault;
  uint32_t first_fault_adc_block;
  uint32_t iq_restarts;
  /* Stage IDs are dream_esp32_profile_stage + 1, or DREAM_PROFILE_ACTIVE_*
     subdivisions; zero means outside a stage.
     The last overrun diagnosis survives receiver restarts. slow_cycles is
     the largest completed non-input/output stage in that failed attempt. */
  uint32_t iq_overrun_stage;
  uint32_t iq_overrun_slow_stage;
  uint32_t iq_overrun_slow_cycles;
  uint32_t acquisition_fft_deferred;
  uint32_t fec_deferred;
  uint32_t adc_completed_blocks;
  /* DDC-produced IQ could not fit the consumer ring. This is a software
     producer/ring overrun, not proof that ADC1's hardware OVR flag fired. */
  uint32_t adc_overruns;
  uint32_t adc_raw_samples;
  /* Last DMA ownership rejection: stage in bits 31:28 (1=entry, 2=after
     DDC), bank+1 in bits 27:24, flags in bits 23:16, CNTR in bits 15:0. */
  uint32_t adc_dma_detail;
  /* Monolithic: first-bank estimate, then a 512-bank measurement against
     TIM2's 100 kHz clock. Split: V3F SysTick0 start-to-start interval. */
  uint32_t adc_measured_rate_hz;
  /* Most recent sparse raw-ADC health window. Codes are right-aligned 12-bit;
     near_rail counts inspected samples <=16 or >=4079. Split inspects 100
     evenly spaced samples per selected DMA bank. */
  uint16_t adc_min_code;
  uint16_t adc_max_code;
  uint16_t adc_mean_code;
  uint16_t adc_near_rail_samples;
  /* Most recent sparse DDC output window, after the channel FIR and post
     gain: signed 16-bit I/Q values handed unchanged to DREAM. */
  int16_t iq_min_i;
  int16_t iq_max_i;
  int16_t iq_min_q;
  int16_t iq_max_q;
  uint32_t ddc_output_pairs;
  uint32_t ddc_dropped_pairs;
  uint32_t ddc_deadline_misses;
  uint32_t ddc_max_block_cycles;
  /* Cumulative ISR cycles, split into 32-bit words for lock-free snapshots.
     Divide by adc_completed_blocks for average block cost. */
  uint32_t ddc_total_cycles_lo;
  uint32_t ddc_total_cycles_hi;
  /* Clipped I/Q component counts at CIC, resampler, and channel-filter
     output respectively. These isolate internal fixed-point overload from
     raw ADC rail clipping. */
  uint32_t ddc_cic_clip_samples;
  uint32_t ddc_resampler_clip_samples;
  uint32_t ddc_output_clip_samples;
  uint32_t ddc_deadline_cycles;
  uint32_t iq_waits;
  uint32_t iq_max_queued_pairs;
  uint32_t iq_consumed_pairs;
  uint32_t pcm_submitted_blocks;
  uint32_t pcm_completed_blocks;
  uint32_t pcm_underruns;
  uint32_t pcm_concealed_samples;
  uint32_t pcm_stretched_frames;
  uint32_t pcm_shrunk_frames;
  uint32_t pcm_waits;
  uint32_t pcm_dropped_samples;
  /* Output-only errors do not stop RF reception. DMA/format failures disable
     the PCM sink; an underrun instead refills and restarts its queue. */
  uint32_t pcm_output_errors;
  uint32_t pcm_output_disabled;
  uint32_t pcm_queued_samples;
  uint32_t pcm_max_queued_blocks;
  uint32_t pcm_samples;
  uint32_t pcm_input_peak;
  uint32_t pcm_dma_peak;
  uint32_t max_iq_wait_cycles;
  uint32_t max_pcm_wait_cycles;
  /* Cumulative DWT profiling normalized against the ADC sample clock.
     Permille values make long-running telemetry independent of CYCCNT wrap. */
  uint32_t cpu_busy_permille;
  uint32_t cpu_headroom_permille;
  uint32_t xhe_decode_calls;
  uint32_t xhe_decode_average_cycles;
  uint32_t xhe_decode_max_cycles;
  uint32_t adc_timer_clock_hz;
  uint32_t adc_timer_divisor;
  uint32_t adc_sample_rate_hz;
  uint32_t iq_sample_rate_hz;
  uint32_t rf_tune_hz;
  uint32_t pcm_clock_hz;
  uint32_t pcm_i2s_divisor;
  uint32_t pcm_half_cycles;
  uint32_t dream_heap_current;
  uint32_t dream_heap_peak;
  uint32_t dream_heap_largest_free;
  uint32_t dream_heap_live_blocks;
  uint32_t dream_heap_failures;
  uint32_t dream_heap_last_failed_request;
  uint32_t dream_heap_largest_failed_request;
  uint32_t dream_heap_last_failed_caller;
  uint32_t dream_heap_integrity;
  uint32_t first_dream_heap_integrity;
  uint32_t first_fdk_heap_integrity;
  uint32_t first_heap_fault_sequence;
  uint32_t fdk_heap_current;
  uint32_t fdk_heap_peak;
  uint32_t fdk_heap_failures;
  uint32_t fdk_heap_integrity;
  uint32_t stack_min_free;
  uint32_t watchdog_feeds;
  uint32_t watchdog_reset_boot;
  int32_t decoder_result;
  /* V3F DDC split handshake state (zeros in the monolithic build):
     command_ack / applied_seq echo the V3F mailboxes, blocks counts
     completed front-end blocks, v3_faults is the V3F's own latch word. */
  uint32_t v3_command_ack;
  uint32_t v3_applied_seq;
  uint32_t v3_blocks;
  uint32_t v3_faults;
  uint32_t v3_polls;
  uint32_t v3_stage;
  int32_t io_init_result;
  uint32_t io_initialized;
  uint32_t io_rf_started;
  float snr_db;
  float mer_db;
  float wmer_msc_db;
  float wmer_fac_db;
  uint32_t audio_superframes;
  uint32_t audio_good_superframes;
  uint32_t audio_access_units;
  uint32_t audio_correct_access_units;
  uint32_t audio_produced_samples;
  int32_t audio_last_decoder_error;
  dream_embedded_msc_debug_stats msc_pipeline;
  uint8_t acquisition;
  uint8_t frame_sync;
  uint8_t fac;
  uint8_t sdc;
  uint8_t msc;
  int8_t selected_audio_service;
  uint8_t rf_channel_profile;
  uint8_t reserved;
} dream_ch32_audio_io_telemetry;

/* Paint the still-unused part of the linker-owned stack. Call first in main. */
void dream_ch32_audio_io_stack_watermark_init(void);

/* Start the independent watchdog at its maximum approximately 26-second
   timeout. Status callbacks feed it only while decoding advances and every
   latched real-time/memory/stack health condition remains sound. */
void dream_ch32_audio_io_watchdog_start(uint32_t watchdog_reset_boot);

/* Configure first-Nyquist RF capture on the board-selected ADC pin. Capture
   starts on the first IQ-source call, then the real RF stream is mixed and
   decimated to 48 ksps complex I/Q before DREAM sees it. PCM5102A output is
   configured here and fed by continuous circular DMA. */
int dream_ch32_audio_io_init(uint32_t iq_sample_rate, uint32_t rf_tune_hz);
void dream_ch32_audio_io_stop(void);

/* After stopping capture and destroying the receiver, retry an isolated IQ
   overrun only if heap and stack health still pass. Returns one after a new
   IO attempt is initialized, zero for a fatal/unrecoverable condition. Capture
   remains stopped until the newly constructed receiver first asks for IQ. */
int dream_ch32_audio_io_recover_iq_overrun(void);

/* Direct DREAM callback implementations. */
int dream_ch32_audio_io_iq_source(int16_t *samples, size_t sample_count,
                                  void *context);
int dream_ch32_audio_io_pcm_sink(const int16_t *samples, size_t sample_count,
                                 uint32_t sample_rate, uint32_t channels,
                                 void *context);
void dream_ch32_audio_io_status_sink(const dream_esp32_status *status,
                                     void *context);

void dream_ch32_audio_io_set_decoder_result(int result);
uint32_t dream_ch32_audio_io_adc_bank_samples(void);
void dream_ch32_audio_io_get_telemetry(
    dream_ch32_audio_io_telemetry *telemetry);

/* Select the final 48-ksps RF channel filter at runtime. The STM32 wrapper
   masks its ADC DMA interrupt across the short history reset. */
int dream_ch32_audio_io_set_rf_channel_profile(uint32_t profile);

/* Replace approximately two seconds of an already-running PCM DMA stream
   with a 1 kHz stereo diagnostic tone. Returns zero until PCM DMA has started
   and one when the tone was armed. The decoder queue is still drained, so
   this diagnostic cannot create artificial backpressure or heap activity. */
int dream_ch32_audio_io_start_test_tone(void);

/* Insert an eight-second 1 kHz tone at the decoded-PCM input of the software
   reservoir. Unlike the DAC tone above, this exercises every queue bank, the
   queue reader, elastic-rate conversion, and I2S DMA refill. */
int dream_ch32_audio_io_start_queued_test_tone(void);

/* Optional board hook.  The weak default is a no-op; an application may
   override it to stream the already-bounded snapshot over USB/UART/SWO. */
void dream_ch32_audio_io_publish(
    const dream_ch32_audio_io_telemetry *telemetry);

#ifdef __cplusplus
}
#endif

#endif
