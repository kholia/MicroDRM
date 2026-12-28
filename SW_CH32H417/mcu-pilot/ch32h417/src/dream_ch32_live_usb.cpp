#include "dream_ch32_live_usb.h"

extern "C" int32_t dream_ch32_ffmpeg_decode_debug[18] __attribute__((weak));
extern "C" uintptr_t dream_ch32_ffmpeg_alloc_failure[4] __attribute__((weak));
extern "C" uint32_t dream_ch32_control_fifo_drops[2] __attribute__((weak));
extern "C" uint32_t dream_ch32_xhe_parser_debug[8] __attribute__((weak));
extern "C" uint32_t dream_ch32_audio_input_overruns __attribute__((weak));

#include "dream_ch32_audio_io.h"
#include "dream_ch32_rf_ddc.h"
#include "dream_ch32_usb_audio.h"
#include "dream_ch32_usb_console.h"
#include "dream_esp32_profile.h"
#include "debug.h"
#include "ch32h417_usbfs_device.h"
#include "UART.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern "C" {
volatile uint32_t usb_diag[16] = {};
extern volatile unsigned dream_ch32_freq_acq_decisions;
extern volatile unsigned dream_ch32_freq_acq_matches;
extern volatile int dream_ch32_freq_acq_hz;
}

namespace {

// Keep buffers fixed and bounded: this code runs beside the live decoder and
// never allocates. The native-rate FFmpeg build stages one complete PCM
// access unit and keeps endpoint traffic moving on USB IN completion.
constexpr size_t kLineCapacity = 1024;
constexpr size_t kEventQueueCapacity = 8;
__attribute__((section(".dma_buffers.usb_audio"), aligned(32)))
char line[kLineCapacity];
struct UsbAudio {
  uint8_t packet[kUsbAudioPacket];
  size_t length, offset;
  uint32_t sequence, position, generation, sent, dropped, rate;
  bool requested, active;
};
__attribute__((section(".dma_buffers.usb_audio"), aligned(32)))
UsbAudio audio;
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
// The ADC bank has a hard deadline. The configured CDC bulk endpoint can
// retry a delayed IN token without losing audio or disturbing the ADC.
// V5F with eight nesting levels encodes preemption priority in bits 7:5.
constexpr uint8_t kUsbAudioIrqPriority = 1u << 5;
constexpr uint32_t kUsbPcmPrefixSamples = 4096;
constexpr uint32_t kUsbPcmSamples = kUsbPcmPrefixSamples + 4096;
static_assert(kUsbPcmPrefixSamples % (2 * kUsbAudioFrames) == 0,
              "USB PCM bank alignment");
#ifdef DREAM_CH32_USB_ITCM
#define USB_PCM_STORAGE ".ffmpeg_pcm_prefix_dtcm"
#define USB_ITCM_CODE __attribute__((section(".load.usb")))
#else
#define USB_PCM_STORAGE ".ffmpeg_audio_workspace"
#define USB_ITCM_CODE
#endif
__attribute__((section(USB_PCM_STORAGE), aligned(32)))
int16_t usb_pcm[kUsbPcmPrefixSamples];
extern "C" int16_t *dream_ch32_live_usb_pcm_tail(void);

struct UsbPcmPending {
  // Main code changes the queue with USB IRQ masked. The IRQ only consumes.
  volatile uint32_t pcm_frames, silence_frames;
  uint32_t pcm_position, silence_position, pcm_offset, last_progress;
  bool pcm_mono;

  void clear() {
    pcm_frames = 0;
    silence_frames = 0;
    pcm_offset = 0;
  }
};
UsbPcmPending pending_pcm;
bool compact_usb_requested, compact_usb_active;
#endif
bool command_prefix;
int32_t last_aac_stage = -1;
int32_t last_aac_error;
uintptr_t last_aac_alloc_caller;

bool aac_diagnostic_changed() {
  if (dream_ch32_ffmpeg_decode_debug == nullptr ||
      dream_ch32_ffmpeg_alloc_failure == nullptr) return false;
  const int32_t stage = dream_ch32_ffmpeg_decode_debug[14];
  const int32_t error = dream_ch32_ffmpeg_decode_debug[15];
  const uintptr_t caller = dream_ch32_ffmpeg_alloc_failure[2];
  if (stage == last_aac_stage && error == last_aac_error &&
      caller == last_aac_alloc_caller)
    return false;
  last_aac_stage = stage;
  last_aac_error = error;
  last_aac_alloc_caller = caller;
  return true;
}
#ifndef DREAM_CH32_NO_USB_AUDIO
uint32_t usb_audio_cycles() {
  uint32_t value;
  __asm__ volatile("csrr %0, cycle" : "=r"(value));
  return value;
}
#endif

size_t line_length;
size_t line_offset;
/* get_telemetry fills the entire snapshot before latest_valid is set.
   Store this infrequently read state beside the USB line buffer in shared RAM. */
__attribute__((section(".dma_buffers.usb_audio"), aligned(32)))
dream_ch32_audio_io_telemetry latest;
uint32_t last_sequence = UINT32_MAX;
uint32_t last_fault = UINT32_MAX;
uint32_t dropped_reports;
uint32_t dropped_events;
bool latest_valid;
bool snapshot_pending;
bool clear_fault_requested;
bool clear_fault_ack_sent;

enum EventType : uint8_t {
  kEventUsbReady,
  kEventStarted,
  kEventStopped,
  kEventHelp,
  kEventFilterNarrow,
  kEventFilterWide,
  kEventFilterFull,
  kEventFilterFailed,
  kEventMarker,
  kEventFaultClear,
  kEventNoFault,
  kEventProfile,
  kEventProfileMeta,
};

struct PendingEvent {
  EventType type;
  uint8_t value;
  int32_t result;
  uint32_t sequence;
};
PendingEvent events[kEventQueueCapacity];
size_t event_read;
size_t event_write;
size_t event_count;

/* Failed-attempt stage profile. The numbers are captured once, while the
   decoder is stopped in the restart loop, because the next decode() call
   resets the profiler before its lines finish draining. */
struct StageProfile {
  uint32_t calls;
  uint64_t cycles;
  uint32_t max_cycles;
};
StageProfile stage_profile[DREAM_PROFILE_STAGE_COUNT];
uint8_t profile_next_stage;
bool profile_dump_active;
struct { uint32_t adc_completed_blocks, adc_sample_rate_hz; } profile_telemetry;

const char *profile_stage_name(uint32_t stage) {
  static const char *const names[DREAM_PROFILE_STAGE_COUNT] = {
      "input",     "input-resample", "frequency-sync", "time-sync",
      "ofdm-fft",  "pilot-sync",     "channel-estimate", "cell-demap",
      "fac-sdc-msc", "split",        "utilize",         "audio-worker",
      "pcm-output", "fec-metric",    "fec-deinterleave", "fec-viterbi",
      "fec-reencode", "chan-time-interpolate", "chan-time-track",
      "chan-freq-interpolate", "chan-equalize", "chan-snr-stats",
      "audio-module", "xhe-codec",  "audio-post",
      "msc-interleave", "msc-demux", "graph-init", "rf-input-wait", "pcm-wait"};
  return stage < DREAM_PROFILE_STAGE_COUNT ? names[stage] : "unknown";
}

class LineWriter {
 public:
  LineWriter(char *buffer, size_t capacity)
      : begin_(buffer), current_(buffer), end_(buffer + capacity - 1u),
        truncated_(false) {}

  __attribute__((noinline)) void character(char value) {
    if (current_ == end_) {
      truncated_ = true;
      return;
    }
    *current_++ = value;
  }

  __attribute__((noinline)) void text(const char *value) {
    while (*value != '\0') character(*value++);
  }

  __attribute__((noinline)) void unsigned_decimal(uint32_t value) {
    char digits[10];
    size_t count = 0;
    do {
      digits[count++] = static_cast<char>('0' + value % 10u);
      value /= 10u;
    } while (value != 0u && count < sizeof(digits));
    while (count != 0u) character(digits[--count]);
  }

  __attribute__((noinline)) void signed_decimal(int32_t value) {
    if (value < 0) {
      character('-');
      unsigned_decimal(0u - static_cast<uint32_t>(value));
    } else {
      unsigned_decimal(static_cast<uint32_t>(value));
    }
  }

  __attribute__((noinline)) void hex32(uint32_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4)
      character(digits[(value >> shift) & 15u]);
  }

  __attribute__((noinline)) void fixed2(float value) {
    if (!(value == value)) {
      text("nan");
      return;
    }
    if (value > 9999.99f) value = 9999.99f;
    if (value < -9999.99f) value = -9999.99f;
    int32_t scaled = static_cast<int32_t>(
        value * 100.0f + (value >= 0.0f ? 0.5f : -0.5f));
    if (scaled < 0) {
      character('-');
      scaled = -scaled;
    }
    unsigned_decimal(static_cast<uint32_t>(scaled / 100));
    character('.');
    character(static_cast<char>('0' + (scaled / 10) % 10));
    character(static_cast<char>('0' + scaled % 10));
  }

  size_t finish() {
    *current_ = '\0';
    return static_cast<size_t>(current_ - begin_);
  }
  bool truncated() const { return truncated_; }

 private:
  char *begin_;
  char *current_;
  char *end_;
  bool truncated_;
};

constexpr size_t kBootLogCapacity = 12;
bool boot_replay_in_progress;
PendingEvent boot_log[kBootLogCapacity];
size_t boot_log_count;

bool enqueue_event(EventType type, uint8_t value = 0, int32_t result = 0,
                   uint32_t sequence = 0) {
  if (event_count == kEventQueueCapacity) {
    ++dropped_events;
    return false;
  }
  events[event_write] = {type, value, result, sequence};
  event_write = (event_write + 1u) % kEventQueueCapacity;
  ++event_count;
  /* Keep the boot story replayable: a terminal attached after flash misses
     the one-shot startup events, and 'b' re-emits them on demand. */
  if (!boot_replay_in_progress) {
    switch (type) {
      case kEventUsbReady:
      case kEventStarted:
      case kEventStopped:
      case kEventFilterNarrow:
      case kEventFilterWide:
      case kEventFilterFull:
      case kEventFilterFailed:
        if (boot_log_count < kBootLogCapacity)
          boot_log[boot_log_count++] = {type, value, result, sequence};
        break;
      default:
        break;
    }
  }
  return true;
}

void queue_profile_events() {
  while (profile_dump_active && profile_next_stage < DREAM_PROFILE_STAGE_COUNT &&
         event_count + 2u < kEventQueueCapacity) {
    enqueue_event(kEventProfile, profile_next_stage);
    ++profile_next_stage;
    if (profile_next_stage == DREAM_PROFILE_STAGE_COUNT)
      profile_dump_active = false;
  }
}

void start_line() {
  line_offset = 0;
}

const char *receiver_stage_name(uint32_t stage) {
  if (stage == 0u) return "idle";
  if (stage == DREAM_PROFILE_ACTIVE_FAC) return "fac";
  if (stage == DREAM_PROFILE_ACTIVE_SDC) return "sdc";
  if (stage == DREAM_PROFILE_ACTIVE_MSC) return "msc";
  switch (stage - 1u) {
    case DREAM_PROFILE_INPUT: return "input";
    case DREAM_PROFILE_FREQ_SYNC: return "freq";
    case DREAM_PROFILE_TIME_SYNC: return "time";
    case DREAM_PROFILE_OFDM_FFT: return "fft";
    case DREAM_PROFILE_PILOT_SYNC: return "pilot";
    case DREAM_PROFILE_CHANNEL_ESTIMATION: return "channel";
    case DREAM_PROFILE_CELL_DEMAP: return "demap";
    case DREAM_PROFILE_CHANNEL_DECODE: return "fec";
    case DREAM_PROFILE_SPLIT: return "split";
    case DREAM_PROFILE_UTILIZE: return "utilize";
    case DREAM_PROFILE_AUDIO_MODULE: return "audio";
    case DREAM_PROFILE_OUTPUT: return "output";
    default: return "other";
  }
}

void format_snapshot() {
  LineWriter w(line, sizeof(line));
  w.text("DRM seq="); w.unsigned_decimal(latest.sequence);
  w.text(" boot="); w.unsigned_decimal(latest.watchdog_reset_boot);
  w.text(" fault=0x"); w.hex32(latest.fault_flags);
  w.text(" first=0x"); w.hex32(latest.first_fault);
  w.character('/'); w.unsigned_decimal(latest.first_fault_adc_block);
  w.text(" iqr="); w.unsigned_decimal(latest.iq_restarts);
  w.text(" iqwhy="); w.text(receiver_stage_name(latest.iq_overrun_stage));
  w.character('/'); w.text(receiver_stage_name(latest.iq_overrun_slow_stage));
  w.character('/'); w.unsigned_decimal(latest.iq_overrun_slow_cycles);
  w.text(" afdef="); w.unsigned_decimal(latest.acquisition_fft_deferred);
  w.text(" fecdef="); w.unsigned_decimal(latest.fec_deferred);
  w.text(" acq="); w.unsigned_decimal(dream_ch32_freq_acq_decisions);
  w.character('/'); w.unsigned_decimal(dream_ch32_freq_acq_matches);
  w.character('/'); w.signed_decimal(dream_ch32_freq_acq_hz);
  w.text(" rf="); w.unsigned_decimal(latest.rf_tune_hz);
  w.text(" lock=");
  w.character(latest.acquisition ? 'A' : '-');
  w.character(dream_ch32_usb_receive_status(latest.frame_sync, 'F'));
  w.character(dream_ch32_usb_receive_status(latest.fac, 'C'));
  w.character(dream_ch32_usb_receive_status(latest.sdc, 'S'));
  w.character(dream_ch32_usb_receive_status(latest.msc, 'M'));
  w.text(" bw=");
  w.text(latest.rf_channel_profile == DREAM_CH32_RF_CHANNEL_FULL_18K_USB
             ? "18u" : latest.rf_channel_profile == DREAM_CH32_RF_CHANNEL_WIDE_12K_USB
             ? "12u" : "9u");
  w.text(" fs="); w.unsigned_decimal(latest.adc_sample_rate_hz / 1000u);
  w.character('k');
  w.text(" snr="); w.fixed2(latest.snr_db);
  w.text(" mer="); w.fixed2(latest.mer_db);
  w.text(" wm="); w.fixed2(latest.wmer_msc_db);
  w.text(" wf="); w.fixed2(latest.wmer_fac_db);
  w.text(" msc="); w.unsigned_decimal(latest.msc_pipeline.deinterleaver_blocks);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.deinterleaver_resets);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.reset_push);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.reset_symbol_id);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.reset_frame_id);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.reset_cell_count);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.mlc_blocks);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.demux_blocks);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.audio_buffer_bits);
  w.character('/'); w.unsigned_decimal(latest.msc_pipeline.audio_required_bits);
  w.text(" aov="); w.unsigned_decimal(&dream_ch32_audio_input_overruns != nullptr
      ? dream_ch32_audio_input_overruns : 0u);
  w.text(" aud="); w.unsigned_decimal(latest.audio_superframes);
  w.character('/'); w.unsigned_decimal(latest.audio_good_superframes);
  w.character('/'); w.unsigned_decimal(latest.audio_access_units);
  w.character('/'); w.unsigned_decimal(latest.audio_correct_access_units);
  w.character('/'); w.unsigned_decimal(latest.audio_produced_samples);
  w.character('/'); w.signed_decimal(latest.audio_last_decoder_error);
  w.text(" svc="); w.signed_decimal(latest.selected_audio_service);
  w.text(" adc="); w.unsigned_decimal(latest.adc_raw_samples);
  w.character('/'); w.unsigned_decimal(latest.adc_completed_blocks);
  w.character('/'); w.unsigned_decimal(latest.adc_overruns);
  w.text(" dm=0x"); w.hex32(latest.adc_dma_detail);
  w.text(" ar="); w.unsigned_decimal(latest.adc_measured_rate_hz);
  w.text(" av="); w.unsigned_decimal(latest.adc_min_code);
  w.character('/'); w.unsigned_decimal(latest.adc_max_code);
  w.character('/'); w.unsigned_decimal(latest.adc_mean_code);
  w.character('/'); w.unsigned_decimal(latest.adc_near_rail_samples);
  w.text(" iv="); w.signed_decimal(latest.iq_min_i);
  w.character('/'); w.signed_decimal(latest.iq_max_i);
  w.character('/'); w.signed_decimal(latest.iq_min_q);
  w.character('/'); w.signed_decimal(latest.iq_max_q);
  w.text(" ddc="); w.unsigned_decimal(latest.ddc_output_pairs);
  w.character('/'); w.unsigned_decimal(latest.ddc_dropped_pairs);
  w.character('/'); w.unsigned_decimal(latest.ddc_deadline_misses);
  w.character('/'); w.unsigned_decimal(latest.ddc_max_block_cycles);
  w.text(" dc="); w.unsigned_decimal(latest.ddc_total_cycles_hi);
  w.character('/'); w.unsigned_decimal(latest.ddc_total_cycles_lo);
  w.text(" ds="); w.unsigned_decimal(latest.ddc_cic_clip_samples);
  w.character('/'); w.unsigned_decimal(latest.ddc_resampler_clip_samples);
  w.character('/'); w.unsigned_decimal(latest.ddc_output_clip_samples);
  w.text(" iq="); w.unsigned_decimal(latest.iq_consumed_pairs);
  w.character('/'); w.unsigned_decimal(latest.iq_max_queued_pairs);
  w.character('/'); w.unsigned_decimal(latest.iq_waits);
  w.text(" iqq=");
  w.unsigned_decimal(latest.ddc_output_pairs >= latest.iq_consumed_pairs
      ? latest.ddc_output_pairs - latest.iq_consumed_pairs : 0u);
  w.text(" pcm="); w.unsigned_decimal(latest.pcm_samples);
  w.character('/'); w.unsigned_decimal(latest.pcm_submitted_blocks);
  w.character('/'); w.unsigned_decimal(latest.pcm_completed_blocks);
  w.character('/'); w.unsigned_decimal(latest.pcm_underruns);
  w.character('/'); w.unsigned_decimal(latest.pcm_waits);
  w.character('/'); w.unsigned_decimal(latest.pcm_dropped_samples);
  w.text(" pc="); w.unsigned_decimal(latest.pcm_concealed_samples);
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  w.text(" pcclk="); w.unsigned_decimal(latest.pcm_clock_hz);
  w.character('/'); w.unsigned_decimal(latest.pcm_i2s_divisor);
  w.character('/'); w.unsigned_decimal(latest.pcm_half_cycles);
#endif
  w.text(" pout="); w.unsigned_decimal(latest.pcm_output_disabled);
  w.character('/'); w.hex32(latest.pcm_output_errors);
  w.text(" pa="); w.unsigned_decimal(latest.pcm_stretched_frames);
  w.character('/'); w.unsigned_decimal(latest.pcm_shrunk_frames);
  w.text(" pq="); w.unsigned_decimal(latest.pcm_queued_samples);
  w.character('/'); w.unsigned_decimal(latest.pcm_max_queued_blocks);
  w.text(" pmax="); w.unsigned_decimal(latest.pcm_input_peak);
  w.character('/'); w.unsigned_decimal(latest.pcm_dma_peak);
  w.text(" cpu="); w.unsigned_decimal(latest.cpu_busy_permille);
  w.character('/'); w.unsigned_decimal(latest.cpu_headroom_permille);
  w.text(" xhe="); w.unsigned_decimal(latest.xhe_decode_calls);
  w.character('/'); w.unsigned_decimal(latest.xhe_decode_average_cycles);
  w.character('/'); w.unsigned_decimal(latest.xhe_decode_max_cycles);
  w.text(" dh="); w.unsigned_decimal(latest.dream_heap_current);
  w.character('/'); w.unsigned_decimal(latest.dream_heap_peak);
  w.character('/'); w.unsigned_decimal(latest.dream_heap_largest_free);
  w.character('/'); w.unsigned_decimal(latest.dream_heap_failures);
  w.character('/'); w.unsigned_decimal(latest.dream_heap_integrity);
  w.text(" hfail="); w.unsigned_decimal(latest.dream_heap_last_failed_request);
  w.character('/'); w.unsigned_decimal(latest.dream_heap_largest_failed_request);
  w.character('/'); w.hex32(latest.dream_heap_last_failed_caller);
  w.text(" fh="); w.unsigned_decimal(latest.fdk_heap_current);
  w.character('/'); w.unsigned_decimal(latest.fdk_heap_peak);
  w.character('/'); w.unsigned_decimal(latest.fdk_heap_failures);
  w.character('/'); w.unsigned_decimal(latest.fdk_heap_integrity);
  w.text(" stack="); w.unsigned_decimal(latest.stack_min_free);
  w.text(" wd="); w.unsigned_decimal(latest.watchdog_feeds);
  w.character('/'); w.unsigned_decimal(latest.watchdog_reset_boot);
  w.text(" result="); w.signed_decimal(latest.decoder_result);
  w.text(" v3="); w.unsigned_decimal(latest.v3_command_ack);
  w.character('/'); w.unsigned_decimal(latest.v3_applied_seq);
  w.character('/'); w.unsigned_decimal(latest.v3_blocks);
  w.text("/0x"); w.hex32(latest.v3_faults);
  w.character('/'); w.unsigned_decimal(latest.v3_polls);
  w.character('/'); w.unsigned_decimal(latest.v3_stage);
  w.text(" io="); w.signed_decimal(latest.io_init_result);
  w.character('/'); w.unsigned_decimal(latest.io_initialized);
  w.character('/'); w.unsigned_decimal(latest.io_rf_started);
  w.text(" us="); w.unsigned_decimal(usb_diag[10]);
  w.character('/'); w.unsigned_decimal(usb_diag[12]);
  w.character('/'); w.unsigned_decimal(usb_diag[13]);
  w.character('/'); w.unsigned_decimal(usb_diag[14]);
  w.text(" usb_drop="); w.unsigned_decimal(dropped_reports);
  w.text(" event_drop="); w.unsigned_decimal(dropped_events);
  w.text(" cfifo=");
  w.unsigned_decimal(dream_ch32_control_fifo_drops ? dream_ch32_control_fifo_drops[0] : 0);
  w.character('/');
  w.unsigned_decimal(dream_ch32_control_fifo_drops ? dream_ch32_control_fifo_drops[1] : 0);
  if (dream_ch32_xhe_parser_debug) {
    w.text(" xhp=");
    for (unsigned i = 0; i < 8; ++i) {
      if (i) w.character('/');
      w.unsigned_decimal(dream_ch32_xhe_parser_debug[i]);
    }
  }
  w.text(" ucap="); w.unsigned_decimal(audio.active);
  w.character('/'); w.unsigned_decimal(audio.sent);
  w.character('/'); w.unsigned_decimal(audio.dropped);
  w.text("\r\n");
  line_length = w.finish();

  // Keep a valid bounded line even if a lifetime counter eventually makes
  // the complete record too long. This mirrors H743's compact fallback.
  if (w.truncated()) {
    LineWriter compact(line, sizeof(line));
    compact.text("DRM seq="); compact.unsigned_decimal(latest.sequence);
    compact.text(" fault=0x"); compact.hex32(latest.fault_flags);
    compact.text(" dm=0x"); compact.hex32(latest.adc_dma_detail);
    compact.text(" adc="); compact.unsigned_decimal(latest.adc_min_code);
    compact.character('/'); compact.unsigned_decimal(latest.adc_max_code);
    compact.text(" iv="); compact.signed_decimal(latest.iq_min_i);
    compact.character('/'); compact.signed_decimal(latest.iq_max_i);
    compact.character('/'); compact.signed_decimal(latest.iq_min_q);
    compact.character('/'); compact.signed_decimal(latest.iq_max_q);
    compact.text(" ddc="); compact.unsigned_decimal(latest.ddc_deadline_misses);
    compact.text(" telemetry=compact\r\n");
    line_length = compact.finish();
  }
  last_sequence = latest.sequence;
  last_fault = latest.fault_flags;
  snapshot_pending = false;
  start_line();
}

void format_event(const PendingEvent &event) {
  LineWriter w(line, sizeof(line));
  switch (event.type) {
    case kEventUsbReady:
      w.text("EVENT usb_ready backend=ffmpeg"
#ifdef DREAM_CH32_V3F_DDC
             " v3fddc"
#endif
             "\r\n");
      break;
    case kEventStarted:
      w.text("EVENT decoder_started backend=ffmpeg"
#ifdef DREAM_CH32_V3F_DDC
             " v3fddc"
#endif
             "\r\n");
      break;
    case kEventStopped:
      w.text("EVENT decoder_stopped result=");
      w.signed_decimal(event.result);
      w.text("\r\n");
      break;
    case kEventHelp:
      w.text("Fields: fs adc(raw/blocks/IQ-ring-overruns) av iv ddc(max cycles) ");
      w.text("dc=DDC-cycles-hi/lo ds iq=consumed/max/waits iqq=current ");
      w.text("pcm pc pa pq pmax cpu xhe dh ");
      w.text("hfail fh stack wd us usb_drop event_drop; commands: prefix ~ then ");
      w.text("? snapshot, ");
      w.text("h help, p profile, b boot-log replay, c clear fault/reboot, ");
      w.text("n 9k, w 12k, e 18k, a USB audio on, A USB audio off, 0-9 marker\r\n");
      break;
    case kEventFilterNarrow:
      w.text("EVENT rf_filter profile=narrow_9k_usb\r\n");
      break;
    case kEventFilterWide:
      w.text("EVENT rf_filter profile=wide_12k_usb\r\n");
      break;
    case kEventFilterFull:
      w.text("EVENT rf_filter profile=full_18k_usb\r\n");
      break;
    case kEventFilterFailed:
      w.text("EVENT rf_filter profile_change_failed\r\n");
      break;
    case kEventMarker:
      w.text("EVENT marker id="); w.unsigned_decimal(event.value);
      w.text(" seq="); w.unsigned_decimal(event.sequence);
      w.text("\r\n");
      break;
    case kEventFaultClear:
      w.text("EVENT fault_clear rebooting\r\n");
      clear_fault_ack_sent = true;
      break;
    case kEventNoFault:
      w.text("EVENT fault_clear no_fault\r\n");
      break;
    case kEventProfile: {
      const StageProfile &stage = stage_profile[event.value];
      const uint32_t kilocycles = static_cast<uint32_t>(
          stage_profile[event.value].cycles / 1000u);
      w.text("PROFILE stage=");
      w.text(profile_stage_name(event.value));
      w.text(" calls=");
      w.unsigned_decimal(stage.calls);
      w.text(" kcycles=");
      w.unsigned_decimal(kilocycles);
      w.text(" kavg=");
      w.unsigned_decimal(stage.calls != 0u ? kilocycles / stage.calls : 0u);
      w.text(" kmax=");
      w.unsigned_decimal(stage.max_cycles / 1000u);
      w.text("\r\n");
      /* Release the latch after the final frozen row is formatted. Leaving
         it at STAGE_COUNT made every subsequent ~p silently do nothing. */
      if (event.value + 1u == DREAM_PROFILE_STAGE_COUNT)
        profile_next_stage = 0;
      break;
    }
    case kEventProfileMeta:
#ifdef DREAM_CH32_V3F_DDC
      w.text("PROFILE_META version=2 stages=");
#else
      w.text("PROFILE_META version=4 stages=");
#endif
      w.unsigned_decimal(DREAM_PROFILE_STAGE_COUNT);
      w.text(" core_hz="); w.unsigned_decimal(SystemCoreClock);
      w.text(" adc_blocks="); w.unsigned_decimal(profile_telemetry.adc_completed_blocks);
      w.text(" bank_samples="); w.unsigned_decimal(dream_ch32_audio_io_adc_bank_samples());
      w.text(" sample_rate_hz="); w.unsigned_decimal(profile_telemetry.adc_sample_rate_hz);
      w.text("\r\n");
      break;
  }
  line_length = w.finish();
  start_line();
}

void queue_snapshot() {
  dream_ch32_audio_io_get_telemetry(&latest);
  latest_valid = true;
  if (snapshot_pending) ++dropped_reports;
  snapshot_pending = true;
}

void process_command(uint8_t command) {
  /* Echoed console words contain every single-letter control, including
     clear/reboot and RF filter selection. Guard all controls, not just PCM. */
  if (!dream_ch32_usb_console_command(command, command_prefix))
    return;
  if (command == 'a' || command == 'A') {
#ifndef DREAM_CH32_NO_USB_AUDIO
    audio.requested = command == 'a';
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
    if (command == 'A') compact_usb_requested = false;
#endif
#endif
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
  } else if (command == 'm') {
    compact_usb_requested = true;
#endif
  } else if (command == '?' || command == 's') {
    queue_snapshot();
  } else if (command == 'h') {
    enqueue_event(kEventHelp);
  } else if (command == 'p') {
    dream_ch32_live_usb_request_profile_dump();
  } else if (command == 'n') {
    const int result = dream_ch32_audio_io_set_rf_channel_profile(
        DREAM_CH32_RF_CHANNEL_NARROW_9K);
    enqueue_event(result == 0 ? kEventFilterNarrow : kEventFilterFailed);
  } else if (command == 'w') {
    const int result = dream_ch32_audio_io_set_rf_channel_profile(
        DREAM_CH32_RF_CHANNEL_WIDE_12K_USB);
    enqueue_event(result == 0 ? kEventFilterWide : kEventFilterFailed);
  } else if (command == 'e') {
    const int result = dream_ch32_audio_io_set_rf_channel_profile(
        DREAM_CH32_RF_CHANNEL_FULL_18K_USB);
    enqueue_event(result == 0 ? kEventFilterFull : kEventFilterFailed);
  } else if (command == 'b') {
    boot_replay_in_progress = true;
    for (size_t i = 0; i < boot_log_count; ++i)
      enqueue_event(boot_log[i].type, boot_log[i].value, boot_log[i].result,
                    boot_log[i].sequence);
    boot_replay_in_progress = false;
  } else if (command == 'c' || command == 'C') {
    dream_ch32_audio_io_telemetry status{};
    dream_ch32_audio_io_get_telemetry(&status);
    if (status.fault_flags != 0u || status.first_fault != 0u ||
        status.decoder_result != 0) {
      if (!clear_fault_requested) {
        clear_fault_requested = true;
        if (!enqueue_event(kEventFaultClear))
          clear_fault_ack_sent = true;
      }
    } else {
      enqueue_event(kEventNoFault);
    }
  } else if (command >= '0' && command <= '9') {
    dream_ch32_audio_io_get_telemetry(&latest);
    latest_valid = true;
    enqueue_event(kEventMarker, static_cast<uint8_t>(command - '0'), 0,
                  latest.sequence);
  }
}

void drain_host_commands() {
  uint8_t packet[DEF_USBD_ENDP2_SIZE];
  while (USBFS_DevEnumStatus) {
    uint16_t length = 0;
    NVIC_DisableIRQ(USBFS_IRQn);
    if (Uart.Tx_RemainNum != 0u) {
      const uint16_t slot = Uart.Tx_DealNum;
      length = Uart.Tx_PackLen[slot];
      if (length > sizeof(packet)) length = sizeof(packet);
      const size_t offset = static_cast<size_t>(slot) * DEF_USB_FS_PACK_LEN;
      for (uint16_t i = 0; i < length; ++i)
        packet[i] = UART_Tx_Buf[offset + i];
      Uart.Tx_PackLen[slot] = 0;
      Uart.Tx_DealNum = static_cast<uint16_t>(slot + 1u);
      if (Uart.Tx_DealNum >= DEF_UARTx_TX_BUF_NUM_MAX)
        Uart.Tx_DealNum = 0;
      --Uart.Tx_RemainNum;
      if (Uart.USB_Down_StopFlag &&
          Uart.Tx_RemainNum < DEF_UARTx_TX_BUF_NUM_MAX - 2u) {
        USBFSD->UEP2_RX_CTRL =
            (USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
            USBFS_UEP_R_RES_ACK;
        Uart.USB_Down_StopFlag = 0;
      }
    }
    NVIC_EnableIRQ(USBFS_IRQn);
    if (length == 0u) break;
    for (uint16_t i = 0; i < length; ++i)
      process_command(packet[i]);
  }
}

void prepare_next_line() {
  if (line_offset != line_length) return;
  queue_profile_events();
  if (event_count != 0u) {
    const PendingEvent event = events[event_read];
    event_read = (event_read + 1u) % kEventQueueCapacity;
    --event_count;
    format_event(event);
  } else if (latest_valid && aac_diagnostic_changed()) {
    LineWriter w(line, sizeof(line));
    w.text("EVENT aac stage="); w.signed_decimal(last_aac_stage);
    w.text(" error="); w.signed_decimal(last_aac_error);
    w.text(" alloc="); w.unsigned_decimal(dream_ch32_ffmpeg_alloc_failure[3]);
    w.text(" caller="); w.hex32(last_aac_alloc_caller);
    w.text("\r\n");
    line_length = w.finish();
    start_line();
  } else if (snapshot_pending && latest_valid) {
    format_snapshot();
  } else if (latest_valid &&
             (latest.sequence != last_sequence ||
              latest.fault_flags != last_fault)) {
    format_snapshot();
  }
}

}  // namespace

extern "C" void dream_ch32_live_usb_init(void) {
  /* This state uses NOLOAD shared SRAM, keeping the decoder heap intact. */
  audio = {};
  Delay_Init();
  UART_ParaInit(1);
  USBFS_RCC_Init();
  // A core reset can leave the host's previous USB address active. Hold the
  // pull-up off long enough for the host to observe a disconnect.
  USBFS_Device_Init(DISABLE);
  Delay_Ms(50);
  // USB control transfers must not sit behind the ADC DDC's long DMA ISR.
  // Priority 0 is the PFIC's highest priority; set it before the SDK enables
  // the IRQ so enumeration is responsive from the first SETUP packet.
  NVIC_SetPriority(USBFS_IRQn, 0);
  USBFS_Device_Init(ENABLE);
  enqueue_event(kEventUsbReady);
}

extern "C" void dream_ch32_live_usb_decoder_started(void) {
  enqueue_event(kEventStarted);
}

extern "C" void dream_ch32_live_usb_request_profile_dump(void) {
  if (profile_next_stage != 0u)
    return; /* a previous dump is still draining */
  /* Do not start a partial snapshot when the metadata cannot be queued. */
  if (event_count + 2u >= kEventQueueCapacity)
    return;
  dream_ch32_audio_io_telemetry snapshot{};
  dream_ch32_audio_io_get_telemetry(&snapshot);
  profile_telemetry.adc_completed_blocks = snapshot.adc_completed_blocks;
  profile_telemetry.adc_sample_rate_hz = snapshot.adc_timer_divisor
      ? snapshot.adc_timer_clock_hz / snapshot.adc_timer_divisor
      : snapshot.adc_sample_rate_hz;
  for (int stage = 0; stage < DREAM_PROFILE_STAGE_COUNT; ++stage) {
    dream_profile_stats stats{};
    dream_profile_get_stats(static_cast<dream_esp32_profile_stage>(stage),
                            &stats);
    stage_profile[stage].calls = stats.calls;
    stage_profile[stage].cycles = stats.cycles;
    stage_profile[stage].max_cycles = stats.max_cycles;
  }
  profile_dump_active = true;
  enqueue_event(kEventProfileMeta);
  queue_profile_events();
  dream_ch32_live_usb_poll();
}

extern "C" void dream_ch32_audio_io_publish(
    const dream_ch32_audio_io_telemetry *snapshot) {
  if (snapshot == nullptr)
    return;
  if (snapshot->sequence > 2u && (snapshot->sequence & 15u) != 1u &&
      snapshot->fault_flags == last_fault) {
    dream_ch32_live_usb_poll();
    return;
  }
  if (snapshot_pending && latest.sequence != snapshot->sequence)
    ++dropped_reports;
  latest = *snapshot;
  latest_valid = true;
  snapshot_pending = true;
  dream_ch32_live_usb_poll();
}

// The DREAM decoder runs synchronously in foreground and can spend long
// periods waiting for IQ without publishing telemetry (e.g. before lock).
// The audio-I/O wait path calls this hook after DMA wakeups so CDC output is
// serviced independently of decoder status callbacks.
extern "C" void dream_ch32_audio_io_service(void) {
  dream_ch32_live_usb_poll();
}

extern "C" void dream_ch32_live_usb_stopped(int result) {
  dream_ch32_audio_io_telemetry snapshot{};
  dream_ch32_audio_io_get_telemetry(&snapshot);
  snapshot.decoder_result = result;
  latest = snapshot;
  latest_valid = true;
  snapshot_pending = true;
  enqueue_event(kEventStopped, 0, result);
  dream_ch32_live_usb_poll();
}

namespace {
void lock_usb_tx() {
  NVIC_DisableIRQ(USBFS_IRQn);
  __asm__ volatile("" ::: "memory");
}

void unlock_usb_tx() {
  __asm__ volatile("" ::: "memory");
  NVIC_EnableIRQ(USBFS_IRQn);
}

void submit_ep3(bool binary) {
  const size_t remaining = binary ? audio.length - audio.offset
                                  : line_length - line_offset;
  const size_t count = remaining < DEF_USBD_ENDP3_SIZE
                           ? remaining : DEF_USBD_ENDP3_SIZE;
  const auto* source = binary ? audio.packet + audio.offset
      : reinterpret_cast<const uint8_t*>(line + line_offset);
  if (count == DEF_USBD_ENDP3_SIZE) {
    // Both buffers are aligned, and each preceding fragment was full size.
    static_assert(DEF_USBD_ENDP3_SIZE % 4 == 0, "USB fragment alignment");
    __builtin_memcpy(USBFS_EP3_Buf, __builtin_assume_aligned(source, 4),
                     DEF_USBD_ENDP3_SIZE);
  } else {
    for (size_t i = 0; i < count; ++i)
      USBFS_EP3_Buf[i] = source[i];
  }
  Uart.USB_Up_IngFlag = 1;
  USBFSD->UEP3_TX_LEN = static_cast<uint16_t>(count);
  USBFSD->UEP3_TX_CTRL =
      (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) | USBFS_UEP_T_RES_ACK;
  if (binary) audio.offset += count;
  else line_offset += count;
}

#ifdef DREAM_CH32_ASYNC_USB_AUDIO
USB_ITCM_CODE bool stage_pcm() {
  const uint32_t pcm_frames = pending_pcm.pcm_frames;
  const uint32_t silence_frames = pending_pcm.silence_frames;
  if (pcm_frames == 0 && silence_frames == 0) return false;
  audio.offset = 0;
  pending_pcm.last_progress = usb_audio_cycles();
  if (pcm_frames != 0) {
    const bool packed = compact_usb_active && pending_pcm.pcm_mono;
    const uint32_t limit = packed ? kUsbAudioMonoFrames : kUsbAudioFrames;
    const uint32_t frames = pcm_frames < limit ? pcm_frames : limit;
    const uint32_t offset = pending_pcm.pcm_offset * (pending_pcm.pcm_mono ? 1 : 2);
    const int16_t *samples = offset < kUsbPcmPrefixSamples
        ? usb_pcm + offset
        : dream_ch32_live_usb_pcm_tail() + (offset - kUsbPcmPrefixSamples);
    audio.length = usb_audio_packet(audio.packet, samples, frames, audio.sequence++,
        pending_pcm.pcm_position, packed ? kUsbAudioMono : 0,
        audio.rate, pending_pcm.pcm_mono);
    pending_pcm.pcm_position += frames;
    pending_pcm.pcm_offset += frames;
    pending_pcm.pcm_frames = pcm_frames - frames;
    audio.sent += frames;
  } else {
    const uint32_t frames = silence_frames < 32768 ? silence_frames : 32768;
    audio.length = usb_audio_packet(audio.packet, nullptr, frames,
        audio.sequence++, pending_pcm.silence_position, 4, audio.rate);
    pending_pcm.silence_position += frames;
    pending_pcm.silence_frames = silence_frames - frames;
    audio.sent += frames;
  }
  return true;
}
#endif
}

#ifdef DREAM_CH32_ASYNC_USB_AUDIO
extern "C" int dream_ch32_live_usb_pcm_pending(void) {
  if (pending_pcm.pcm_frames == 0 && pending_pcm.silence_frames == 0)
    return 0;
  lock_usb_tx();
  // A stalled reader must eventually release the decoder. Keep the
  // endpoint's already staged packet intact and report a position gap.
  if (usb_audio_cycles() - pending_pcm.last_progress > SystemCoreClock / 10) {
    audio.dropped += pending_pcm.pcm_frames + pending_pcm.silence_frames;
    pending_pcm.clear();
  }
  const bool pending = pending_pcm.pcm_frames != 0 ||
                       pending_pcm.silence_frames != 0;
  unlock_usb_tx();
  return pending;
}

extern "C" USB_ITCM_CODE void dream_ch32_live_usb_in_complete(void) {
  if (!USBFS_DevEnumStatus || Uart.USB_Up_IngFlag) return;
  if (audio.offset != audio.length)
    submit_ep3(true);
  else if (line_offset != line_length)
    submit_ep3(false);
  else if (!event_count && !snapshot_pending && !clear_fault_requested &&
           stage_pcm())
    submit_ep3(true);
}
#endif

extern "C" void dream_ch32_live_usb_poll(void) {
  if (!USBFS_DevEnumStatus) {
    audio.requested = audio.active = false;
    command_prefix = false;
    audio.offset = audio.length = 0;
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
    pending_pcm.clear();
    compact_usb_requested = compact_usb_active = false;
    NVIC_SetPriority(USBFS_IRQn, 0);
#endif
    return;
  }
  drain_host_commands();
  lock_usb_tx();
  if (Uart.USB_Up_IngFlag || !USBFS_DevEnumStatus) {
    unlock_usb_tx();
    return;
  }
  /* The acknowledgement has completed its USB IN transfer. A whole-chip
     reset discards ADC, DDC, decoder and latched-fault state together, even
     when 'c' arrived before the synchronous decoder returned. */
  if (clear_fault_requested && clear_fault_ack_sent &&
      line_offset == line_length) {
    NVIC_SystemReset();
    for (;;) {}
  }
  /* Serialize binary frames and whole console lines on the same CDC port.
     Never splice text into a packet's header or PCM payload. */
  if (line_offset == line_length && audio.offset == audio.length) {
    if (audio.requested && !audio.active) {
      audio.active = true;
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
      compact_usb_active = compact_usb_requested;
      NVIC_SetPriority(USBFS_IRQn, kUsbAudioIrqPriority);
#endif
      audio.position = audio.sequence = audio.sent = audio.dropped = 0;
      audio.rate = dream_ch32_audio_io_pcm_sample_rate();
      ++audio.generation;
      audio.offset = 0;
      audio.length = usb_audio_packet(audio.packet, nullptr, 0,
          audio.sequence++, 0, 1, audio.rate);
    } else if (!audio.requested && audio.active
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
               && pending_pcm.pcm_frames == 0 && pending_pcm.silence_frames == 0
#endif
               ) {
      audio.active = false;
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
      NVIC_SetPriority(USBFS_IRQn, 0);
#endif
      audio.offset = 0;
      audio.length = usb_audio_packet(audio.packet, nullptr, 0,
          audio.sequence++, audio.position, 2, audio.rate);
    }
  }
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
  if (line_offset == line_length && audio.offset == audio.length &&
      !event_count && !snapshot_pending)
    stage_pcm();
#endif
  const bool binary = line_offset == line_length &&
                      audio.offset != audio.length;
  if (!binary) prepare_next_line();
  if (binary || line_offset != line_length) submit_ep3(binary);
  unlock_usb_tx();
}

#ifndef DREAM_CH32_NO_USB_AUDIO
extern "C" void dream_ch32_live_usb_audio(const int16_t *samples, size_t count,
                                          uint32_t rate, uint32_t channels) {
  if (!audio.requested || samples == nullptr || channels != 2 ||
      (count & 1u) != 0 || !USBFS_DevEnumStatus) return;
  dream_ch32_live_usb_poll();
  if (!audio.active || rate != audio.rate) return;
#ifdef DREAM_CH32_ASYNC_USB_AUDIO
  const uint32_t frames = uint32_t(count / 2);
  if (frames == 0) return;
  bool silence = true, mono = true;
  for (size_t i = 0; (silence || mono) && i < count; i += 2) {
    silence = silence && samples[i] == 0 && samples[i + 1] == 0;
    mono = mono && samples[i] == samples[i + 1];
  }
  lock_usb_tx();
  const uint32_t first = audio.position;
  audio.position += frames;
  if (pending_pcm.pcm_frames == 0 && pending_pcm.silence_frames == 0)
    pending_pcm.last_progress = usb_audio_cycles();
  if (silence &&
      (pending_pcm.silence_frames == 0 ||
       pending_pcm.silence_position + pending_pcm.silence_frames == first)) {
    if (pending_pcm.silence_frames == 0)
      pending_pcm.silence_position = first;
    pending_pcm.silence_frames = pending_pcm.silence_frames + frames;
  } else if (!silence && (mono ? frames : count) <= kUsbPcmSamples &&
             pending_pcm.pcm_frames == 0 && pending_pcm.silence_frames == 0) {
    if (mono) {
      const uint32_t prefix = frames < kUsbPcmPrefixSamples
          ? frames : kUsbPcmPrefixSamples;
      for (uint32_t i = 0; i < prefix; ++i)
        usb_pcm[i] = samples[2 * i];
      if (prefix < frames) {
        int16_t *tail = dream_ch32_live_usb_pcm_tail();
        for (uint32_t i = 0; i < frames - prefix; ++i)
          tail[i] = samples[2 * (prefix + i)];
      }
    } else {
      const size_t prefix = count < kUsbPcmPrefixSamples
          ? count : kUsbPcmPrefixSamples;
      memcpy(usb_pcm, samples, prefix * sizeof(*samples));
      if (prefix < count)
        memcpy(dream_ch32_live_usb_pcm_tail(), samples + prefix,
               (count - prefix) * sizeof(*samples));
    }
    pending_pcm.pcm_mono = mono;
    pending_pcm.pcm_position = first;
    pending_pcm.pcm_offset = 0;
    pending_pcm.pcm_frames = frames;
  } else {
    audio.dropped += frames;
  }
  unlock_usb_tx();
#else
  const uint32_t generation = audio.generation;
  const uint32_t first = audio.position;
  audio.position += uint32_t(count / 2);
  const uint32_t started = usb_audio_cycles();
  size_t done = 0;
  bool silence = count / 2 <= 32768;
  for (size_t i = 0; silence && i < count; ++i)
    silence = samples[i] == 0;
  while (done < count / 2) {
    dream_ch32_live_usb_poll();
    if (!audio.active || !audio.requested || generation != audio.generation) {
      if (generation == audio.generation)
        audio.dropped += uint32_t(count / 2 - done);
      return;
    }
    /* The capture may borrow foreground time, never RF runway. Keep an
       owned partial packet for later polls if the host stops reading. */
    /* Staging one owned packet never needs to wait, even when the input is
       backlogged. Only borrowing further foreground time requires runway. */
    if (audio.offset == audio.length) {
      const size_t left = count / 2 - done;
      const uint32_t frames = silence ? uint32_t(left) :
          (left < kUsbAudioFrames ? uint32_t(left) : kUsbAudioFrames);
      audio.offset = 0;
      audio.length = usb_audio_packet(audio.packet, samples + 2 * done, frames,
          audio.sequence++, first + uint32_t(done), silence ? 4 : 0, audio.rate);
      audio.sent += frames;
      done += frames;
      if (done == count / 2) break;
    }
    if (!dream_ch32_audio_io_usb_audio_ready() || !USBFS_DevEnumStatus ||
        usb_audio_cycles() - started > SystemCoreClock / 20u) {
      audio.dropped += uint32_t(count / 2 - done);
      return;
    }
  }
#endif
  dream_ch32_live_usb_poll();
}
#endif
