#include "dream_esp32.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#ifndef ESP_PLATFORM
#include <cstdio>
#endif

#include "DrmReceiver.h"
#include "datadecoding/Journaline.h"
#include "dream_esp32_profile.h"
#include "dream_esp32_sound.h"
#ifdef DREAM_CH32H417
#include "dream_ch32_allocator.h"
#endif
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#ifdef DREAM_ESP32_TRACE_LARGE_ALLOCS
#include "esp_rom_sys.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#ifdef DREAM_CH32H417
#define ESP_LOGE(tag, format, ...) ((void)0)
#define ESP_LOGI(tag, format, ...) ((void)0)
#else
#define ESP_LOGE(tag, format, ...) \
  std::fprintf(stderr, "E %s: " format "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, format, ...) \
  std::fprintf(stderr, "I %s: " format "\n", tag, ##__VA_ARGS__)
#endif
#endif
#include "sound/soundinterface.h"
#include "util/Settings.h"

namespace {

#ifdef DREAM_CH32H417
alignas(CDRMReceiver) unsigned char receiver_storage[sizeof(CDRMReceiver)];
#endif

CDRMReceiver *construct_receiver(CSettings *settings) {
#ifdef DREAM_CH32H417
  return new (receiver_storage) CDRMReceiver(settings);
#else
  return new CDRMReceiver(settings);
#endif
}

void destroy_receiver(CDRMReceiver *receiver) {
  if (receiver == nullptr)
    return;
#ifdef DREAM_CH32H417
  receiver->~CDRMReceiver();
#else
  delete receiver;
#endif
}

#ifndef DREAM_CH32H417
constexpr const char *kTag = "dream-rx";
#endif

#ifdef ESP_PLATFORM
constexpr size_t kExternalOfdmMaxCarriers = 2048;
alignas(16) static int16_t
    externalOfdmCarriers[2 * kExternalOfdmMaxCarriers];
EXT_RAM_BSS_ATTR alignas(16) static dream_esp32_equalized_cell
    externalEqualizedCells[kExternalOfdmMaxCarriers];
#endif

struct EmbeddedState {
  const uint8_t *iq;
  size_t iq_bytes;
  size_t input_position;
  dream_esp32_iq_source_fn live_source;
  void *live_source_context;
  dream_esp32_ofdm_source_fn ofdm_source;
  void *ofdm_source_context;
  dream_esp32_equalized_source_fn equalized_source;
  void *equalized_source_context;
  uint64_t pcm_hash;
  uint32_t pcm_samples;
  uint32_t pcm_nonzero_samples;
  uint32_t pcm_peak_abs;
  uint32_t output_rate;
  uint32_t pcm_sink_errors;
  bool input_exhausted;
  bool pcm_sink_failed;
  dream_esp32_iq_input_mode iq_input_mode;
  bool receive_filter;
};

EmbeddedState state;
dream_esp32_pcm_sink_fn pcm_sink;
void *pcm_sink_context;
dream_esp32_status_sink_fn status_sink;
void *status_sink_context;
std::atomic<int> requested_audio_service{-1};
std::atomic<int> requested_journaline_object{0};
uint32_t status_sequence;

struct ProfileCounter {
#ifdef DREAM_CH32H417
  /* V5F uses hardware counters, never microsecond timing.  At 24 bytes this
     also uses the old structure's alignment hole for per-call maxima. */
  uint64_t cycles;
  uint64_t instructions;
  uint32_t calls;
  uint32_t max_cycles;
#else
  uint64_t elapsed_us;
  uint64_t cycles;
  uint64_t instructions;
  uint32_t calls;
#endif
};

ProfileCounter profile[DREAM_PROFILE_STAGE_COUNT];
#ifdef ESP_PLATFORM
const char *const profile_names[DREAM_PROFILE_STAGE_COUNT] = {
    "input",          "input-resample", "frequency-sync",
    "time-sync",      "ofdm-fft",       "pilot-sync",
    "channel-estimate", "cell-demap",   "fac-sdc-msc",
    "split",          "utilize",        "audio-worker",
    "pcm-output",     "fec-metric",      "fec-deinterleave",
    "fec-viterbi",    "fec-reencode",    "chan-time-interpolate",
    "chan-time-track", "chan-freq-interpolate", "chan-equalize",
    "chan-snr-stats", "audio-module", "xhe-codec", "audio-post"};
#endif

class EmbeddedSoundIn final : public CSoundInInterface {
 public:
  bool Init(int, int, bool) override { return false; }

  bool Read(CVector<short> &samples, CParameter &) override {
    if (state.live_source != nullptr) {
      if (state.live_source(
              samples.Size() == 0
                  ? nullptr
                  : reinterpret_cast<int16_t *>(&samples[0]),
              static_cast<size_t>(samples.Size()),
              state.live_source_context) != 0) {
        for (int i = 0; i < samples.Size(); ++i)
          samples[i] = 0;
        state.input_exhausted = true;
        return true;
      }
      state.input_position += static_cast<size_t>(samples.Size()) / 2;
      return false;
    }
    const size_t available = state.iq_bytes / 2 - state.input_position;
    const size_t frames = static_cast<size_t>(samples.Size()) / 2;
    if (available == 0) {
      state.input_exhausted = true;
      return true;
    }
    const size_t copied = std::min(available, frames);
    for (size_t i = 0; i < copied; ++i) {
      samples[static_cast<int>(2 * i)] = static_cast<short>(
          static_cast<int8_t>(state.iq[2 * (state.input_position + i)]) * 256);
      samples[static_cast<int>(2 * i + 1)] = static_cast<short>(
          static_cast<int8_t>(state.iq[2 * (state.input_position + i) + 1])
          * 256);
    }
    for (size_t i = copied; i < frames; ++i) {
      samples[static_cast<int>(2 * i)] = 0;
      samples[static_cast<int>(2 * i + 1)] = 0;
    }
    state.input_position += copied;
    if (copied < frames)
      state.input_exhausted = true;
    return false;
  }

  void Enumerate(std::vector<std::string> &names,
                 std::vector<std::string> &descriptions,
                 std::string &default_name) override {
    names.push_back("embedded");
    descriptions.push_back("embedded CS8 IQ");
    default_name = "embedded";
  }
  void SetDev(std::string value) override { device_ = value; }
  std::string GetDev() override { return device_; }
  void Close() override {}
  std::string GetVersion() override { return "ESP32 embedded IQ"; }

 private:
  std::string device_;
};

class ChecksumSoundOut final : public CSoundOutInterface {
 public:
  bool Init(int sample_rate, int, bool) override {
    state.output_rate = static_cast<uint32_t>(sample_rate);
    return false;
  }

  bool Write(CVector<short> &samples) override {
    dream_esp32_consume_pcm(
        samples.Size() == 0
            ? nullptr
            : reinterpret_cast<const int16_t *>(&samples[0]),
        static_cast<size_t>(samples.Size()), state.output_rate, 2);
    return false;
  }

  void Enumerate(std::vector<std::string> &names,
                 std::vector<std::string> &descriptions,
                 std::string &default_name) override {
    names.push_back("checksum");
    descriptions.push_back("PCM checksum sink");
    default_name = "checksum";
  }
  void SetDev(std::string value) override { device_ = value; }
  std::string GetDev() override { return device_; }
  void Close() override {}
  std::string GetVersion() override { return "ESP32 PCM checksum"; }

 private:
  std::string device_;
};

}  // namespace

extern "C" void dream_esp32_set_pcm_sink(dream_esp32_pcm_sink_fn sink,
                                           void *context) {
  pcm_sink = sink;
  pcm_sink_context = context;
}

extern "C" void dream_esp32_set_status_sink(dream_esp32_status_sink_fn sink,
                                              void *context) {
  status_sink = sink;
  status_sink_context = context;
}

extern "C" void dream_esp32_select_audio_service(int service) {
  requested_audio_service.store(service, std::memory_order_relaxed);
}

extern "C" void dream_esp32_request_journaline(int object_id) {
  requested_journaline_object.store(object_id < 0 ? 0 : object_id,
                                     std::memory_order_relaxed);
}

static void copy_embedded_text(char *destination, size_t capacity,
                               const std::string &source) {
  if (capacity == 0)
    return;
  std::strncpy(destination, source.c_str(), capacity - 1);
  destination[capacity - 1] = '\0';
}

static void publish_status(CDRMReceiver *receiver) {
  if (status_sink == nullptr || receiver == nullptr)
    return;

#ifdef DREAM_CH32H417
  const dream_ch32_alloc_phase previous_phase =
      dream_ch32_allocator_set_phase(DREAM_ALLOC_JOURNALINE);
#endif

  dream_esp32_status snapshot{};
  snapshot.sequence = ++status_sequence;
  CParameter *parameters = receiver->GetParameters();
  parameters->Lock();
  const int requested = requested_audio_service.exchange(
      -1, std::memory_order_relaxed);
  if (requested >= 0 && requested < DREAM_EMBEDDED_MAX_SERVICES &&
      parameters->Service[requested].IsActive() &&
      parameters->Service[requested].eAudDataFlag == CService::SF_AUDIO) {
    parameters->SetCurSelAudioService(requested);
  }
  snapshot.snr_db = parameters->GetSNR();
#ifdef DREAM_CH32_NATIVE_PROFILE
  if (std::getenv("IQ_CONFIG_TRACE")) {
    std::fprintf(stderr, "IQ_CONFIG mode=%d occupancy=%d interleaver=%d msc=%d sdc=%d protection=%d/%d carriers=%d cells=%d\n",
        int(parameters->GetWaveMode()), int(parameters->GetSpectrumOccup()),
        int(parameters->eSymbolInterlMode), int(parameters->eMSCCodingScheme),
        int(parameters->eSDCCodingScheme), parameters->MSCPrLe.iPartA,
        parameters->MSCPrLe.iPartB, parameters->CellMappingTable.iNumCarrier,
        parameters->CellMappingTable.iNumUsefMSCCellsPerFrame);
    if ((status_sequence & 15u) == 1u) {
      for (int i = 0; i < MAX_NUM_SERVICES; ++i) {
        const CService& service = parameters->Service[i];
        if (!service.IsActive()) continue;
        const CAudioParam& audio = service.AudioParam;
        std::fprintf(stderr, "IQ_SERVICE index=%d audio=%d coding=%d rate=%d mode=%d stream=%d config_bytes=%zu label=%s config=",
            i, service.eAudDataFlag == CService::SF_AUDIO,
            int(audio.eAudioCoding), int(audio.eAudioSamplRate),
            int(audio.eAudioMode), audio.iStreamID, audio.xHE_AAC_config.size(),
            service.strLabel.c_str());
        for (uint8_t byte : audio.xHE_AAC_config)
          std::fprintf(stderr, "%02x", unsigned(byte));
        std::fprintf(stderr, "\n");
      }
    }
  }
#endif
  snapshot.mer_db = parameters->rMER;
  snapshot.wmer_msc_db = parameters->rWMERMSC;
  snapshot.wmer_fac_db = parameters->rWMERFAC;
  snapshot.acquisition = static_cast<uint8_t>(parameters->GetAcquiState());
  snapshot.frame_sync = static_cast<uint8_t>(
      parameters->ReceiveStatus.FSync.GetStatus());
  snapshot.time_sync = static_cast<uint8_t>(
      parameters->ReceiveStatus.TSync.GetStatus());
  snapshot.fac = static_cast<uint8_t>(parameters->ReceiveStatus.FAC.GetStatus());
  snapshot.sdc = static_cast<uint8_t>(parameters->ReceiveStatus.SDC.GetStatus());
  snapshot.selected_audio_service = static_cast<int8_t>(
      parameters->GetCurSelAudioService());
  snapshot.selected_data_service = static_cast<int8_t>(
      parameters->GetCurSelDataService());
  const int selected_audio = parameters->GetCurSelAudioService();
  snapshot.msc = selected_audio >= 0 &&
                         selected_audio < DREAM_EMBEDDED_MAX_SERVICES
                     ? static_cast<uint8_t>(parameters
                                                ->AudioComponentStatus[
                                                    selected_audio]
                                                .GetStatus())
                     : 0;
  for (int i = 0; i < DREAM_EMBEDDED_MAX_SERVICES; ++i) {
    const CService &service = parameters->Service[i];
    dream_esp32_service &output = snapshot.services[i];
    output.active = service.IsActive();
    output.audio = service.eAudDataFlag == CService::SF_AUDIO;
    output.service_id = service.iServiceID;
    output.status = static_cast<uint8_t>(
        output.audio ? parameters->AudioComponentStatus[i].GetStatus()
                     : parameters->DataComponentStatus[i].GetStatus());
    copy_embedded_text(output.label, sizeof(output.label), service.strLabel);
  }
  parameters->Unlock();

  dream_embedded_audio_debug_stats audio_stats{};
  dream_embedded_audio_debug_snapshot(&audio_stats);
  snapshot.audio_superframes = audio_stats.superframes;
  snapshot.audio_good_superframes = audio_stats.good_superframes;
  snapshot.audio_access_units = audio_stats.access_units;
  snapshot.audio_correct_access_units = audio_stats.correct_access_units;
  snapshot.audio_produced_samples = audio_stats.produced_samples;
  snapshot.audio_last_decoder_error = audio_stats.last_decoder_error;
  dream_embedded_msc_debug_stats msc_stats{};
  dream_embedded_msc_debug_snapshot(&msc_stats);
  snapshot.msc_deinterleaver_blocks = msc_stats.deinterleaver_blocks;
  snapshot.msc_deinterleaver_cells = msc_stats.deinterleaver_cells;
  snapshot.msc_deinterleaver_resets = msc_stats.deinterleaver_resets;
  snapshot.msc_deinterleaver_pending_cells =
      msc_stats.deinterleaver_pending_cells;
  snapshot.msc_stream_frame_cells = msc_stats.stream_frame_cells;
  snapshot.msc_reset_push = msc_stats.reset_push;
  snapshot.msc_reset_symbol_id = msc_stats.reset_symbol_id;
  snapshot.msc_reset_frame_id = msc_stats.reset_frame_id;
  snapshot.msc_reset_cell_count = msc_stats.reset_cell_count;
  snapshot.msc_mlc_blocks = msc_stats.mlc_blocks;
  snapshot.msc_demux_blocks = msc_stats.demux_blocks;
  snapshot.msc_audio_buffer_bits = msc_stats.audio_buffer_bits;
  snapshot.msc_audio_required_bits = msc_stats.audio_required_bits;
  snapshot.msc_payload_enabled = msc_stats.payload_enabled;
  snapshot.acquisition_overlay_active =
      msc_stats.acquisition_overlay_active;

  CDataDecoder *data_decoder = receiver->GetDataDecoder();
  snapshot.journaline_service =
      data_decoder != nullptr &&
      data_decoder->GetAppType() == CDataDecoder::AT_JOURNALINE;
  snapshot.journaline_object_id = requested_journaline_object.load(
      std::memory_order_relaxed);
  if (snapshot.journaline_service) {
    CNews news;
    data_decoder->GetNews(snapshot.journaline_object_id, news);
    snapshot.journaline_item_count = static_cast<uint16_t>(std::min(
        news.vecItem.Size(),
        static_cast<int>(DREAM_EMBEDDED_JOURNALINE_ITEMS)));
    snapshot.journaline_valid = !news.sTitle.empty() ||
                                snapshot.journaline_item_count != 0;
    copy_embedded_text(snapshot.journaline_title,
                       sizeof(snapshot.journaline_title), news.sTitle);
    for (int i = 0; i < snapshot.journaline_item_count; ++i) {
      snapshot.journaline_items[i].link = news.vecItem[i].iLink;
      copy_embedded_text(snapshot.journaline_items[i].text,
                         sizeof(snapshot.journaline_items[i].text),
                         news.vecItem[i].sText);
    }
  }
  status_sink(&snapshot, status_sink_context);
#ifdef DREAM_CH32H417
  dream_ch32_allocator_set_phase(previous_phase);
#endif
}

extern "C" int dream_esp32_consume_pcm(const int16_t *samples,
                                         size_t sample_count,
                                         uint32_t sample_rate,
                                         uint32_t channels) {
  if (sample_count != 0 && samples == nullptr)
    return -1;
  if (state.output_rate == 0)
    state.output_rate = sample_rate;
#ifndef DREAM_DISABLE_PCM_QUALIFICATION_STATS
  for (size_t i = 0; i < sample_count; ++i) {
    const uint16_t value = static_cast<uint16_t>(samples[i]);
    const int32_t signed_value = samples[i];
    const uint32_t magnitude = static_cast<uint32_t>(
        signed_value < 0 ? -signed_value : signed_value);
    if (signed_value != 0)
      ++state.pcm_nonzero_samples;
    state.pcm_peak_abs = std::max(state.pcm_peak_abs, magnitude);
    state.pcm_hash ^= value & 0xffu;
    state.pcm_hash *= UINT64_C(1099511628211);
    state.pcm_hash ^= value >> 8;
    state.pcm_hash *= UINT64_C(1099511628211);
  }
#endif
  state.pcm_samples += static_cast<uint32_t>(sample_count);
  if (pcm_sink != nullptr && !state.pcm_sink_failed && sample_count != 0 &&
      pcm_sink(samples, sample_count, sample_rate, channels,
               pcm_sink_context) != 0) {
    state.pcm_sink_failed = true;
    ++state.pcm_sink_errors;
    ESP_LOGE(kTag, "PCM sink failed; continuing decode for diagnostics");
    return -1;
  }
  return 0;
}

extern "C" void dream_esp32_profile_reset(void) {
  std::memset(profile, 0, sizeof(profile));
}

extern "C" void dream_esp32_profile_add(dream_esp32_profile_stage stage,
                                          int64_t us) {
#ifdef DREAM_CH32H417
  (void)stage;
  (void)us;
#else
  if (stage < 0 || stage >= DREAM_PROFILE_STAGE_COUNT || us < 0)
    return;
  profile[stage].elapsed_us += static_cast<uint64_t>(us);
  ++profile[stage].calls;
#endif
}

extern "C" void dream_profile_add_counters(
    dream_esp32_profile_stage stage, uint32_t cycles, uint32_t instructions) {
  if (stage < 0 || stage >= DREAM_PROFILE_STAGE_COUNT)
    return;
  profile[stage].cycles += cycles;
  profile[stage].instructions += instructions;
  ++profile[stage].calls;
#ifdef DREAM_CH32H417
  profile[stage].max_cycles = std::max(profile[stage].max_cycles, cycles);
#endif
}

extern "C" void dream_profile_get_stats(dream_esp32_profile_stage stage,
                                           dream_profile_stats *stats) {
  if (stats == nullptr)
    return;
  *stats = {};
  if (stage < 0 || stage >= DREAM_PROFILE_STAGE_COUNT)
    return;
#ifndef DREAM_CH32H417
  stats->elapsed_us = profile[stage].elapsed_us;
#endif
  stats->cycles = profile[stage].cycles;
  stats->instructions = profile[stage].instructions;
  stats->calls = profile[stage].calls;
#ifdef DREAM_CH32H417
  stats->max_cycles = profile[stage].max_cycles;
#endif
}

extern "C" void dream_esp32_profile_dump(void) {
#ifndef ESP_PLATFORM
  return;
#else
  uint64_t exclusive_us = 0;
  for (int i = 0; i < DREAM_PROFILE_EXCLUSIVE_STAGE_COUNT; ++i) {
    if (i != DREAM_PROFILE_AUDIO_DECODE)
      exclusive_us += profile[i].elapsed_us;
  }
  ESP_LOGI(kTag,
           "profile exclusive_total_us=%llu (core-1 audio runs concurrently)",
           static_cast<unsigned long long>(exclusive_us));
  for (int i = 0; i < DREAM_PROFILE_STAGE_COUNT; ++i) {
    const uint64_t elapsed = profile[i].elapsed_us;
    const uint32_t calls = profile[i].calls;
    const uint64_t average = calls == 0 ? 0 : elapsed / calls;
    const uint64_t permille = exclusive_us == 0 ? 0 : elapsed * 1000 / exclusive_us;
    ESP_LOGI(kTag,
             "profile stage=%s elapsed_us=%llu calls=%u avg_us=%llu pct=%llu.%llu",
             profile_names[i], static_cast<unsigned long long>(elapsed), calls,
             static_cast<unsigned long long>(average),
             static_cast<unsigned long long>(permille / 10),
             static_cast<unsigned long long>(permille % 10));
  }
#endif
}

CSoundInInterface *dream_esp32_create_sound_in() {
  return new EmbeddedSoundIn();
}

CSoundOutInterface *dream_esp32_create_sound_out() {
  return new ChecksumSoundOut();
}

#ifdef ESP_PLATFORM
#ifndef DREAM_ESP32_INTERNAL_ALLOC_MAX
#define DREAM_ESP32_INTERNAL_ALLOC_MAX 0
#endif
#ifndef DREAM_ESP32_INTERNAL_ALLOC_RESERVE
#define DREAM_ESP32_INTERNAL_ALLOC_RESERVE 98304
#endif
void *operator new(std::size_t bytes) {
  void *memory = nullptr;
  const size_t internal_free =
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (DREAM_ESP32_INTERNAL_ALLOC_MAX != 0 &&
      bytes <= DREAM_ESP32_INTERNAL_ALLOC_MAX &&
      internal_free >= DREAM_ESP32_INTERNAL_ALLOC_RESERVE + bytes) {
    memory = heap_caps_malloc(bytes, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  }
  if (memory == nullptr)
    memory = heap_caps_malloc(bytes, MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM);
  if (memory == nullptr)
    memory = heap_caps_malloc(bytes, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  if (memory == nullptr) {
    ESP_LOGE(kTag, "operator new failed bytes=%u psram_free=%u internal_free=%u",
             static_cast<unsigned>(bytes),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    throw std::bad_alloc();
  }
#ifdef DREAM_ESP32_TRACE_LARGE_ALLOCS
  if (bytes >= 32U * 1024U)
    esp_rom_printf("dream-large-alloc bytes=%u ptr=%p caller=%p psram-free=%u\n",
                   static_cast<unsigned>(bytes), memory,
                   __builtin_return_address(0),
                   static_cast<unsigned>(
                       heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
#endif
  return memory;
}

void *operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void *memory) noexcept { heap_caps_free(memory); }
void operator delete[](void *memory) noexcept { heap_caps_free(memory); }
void operator delete(void *memory, std::size_t) noexcept { heap_caps_free(memory); }
void operator delete[](void *memory, std::size_t) noexcept {
  heap_caps_free(memory);
}
#endif

static int decode(uint32_t sample_rate, dream_esp32_report *report) {
#if defined(DREAM_CH32H417) && defined(__riscv)
  extern void dream_ch32_fixture_stage(uint32_t) __attribute__((weak));
  extern uint32_t dream_ch32_fixture_drain_limit(void)
      __attribute__((weak));
  if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(1);
#endif
  *report = {};
  state.pcm_hash = UINT64_C(1469598103934665603);
  status_sequence = 0;
  dream_esp32_profile_reset();

  CSettings settings;
  settings.Put("Receiver", "sampleratesig", static_cast<int>(sample_rate));
#if defined(DREAM_XHE_CODEC_FFMPEG) && defined(DREAM_CH32_XHE_PCM_RATE)
  settings.Put("Receiver", "samplerateaud", DREAM_CH32_XHE_PCM_RATE);
#elif defined(DREAM_XHE_CODEC_FFMPEG)
  /* Match the native 32 kHz Pune xHE-AAC output and the STM32 I2S clock;
     avoid a permanent 3:2 software expansion before the bounded PCM queue. */
  settings.Put("Receiver", "samplerateaud", 32000);
#else
  settings.Put("Receiver", "samplerateaud", 48000);
#endif
  settings.Put("Receiver", "snddevin", "embedded");
  settings.Put("Receiver", "snddevout", "checksum");
  /* A zero-IF stream uses the direct analytic handoff.  When the hardware is
     tuned to the lower channel edge, preserve its positive-frequency (USB)
     placement and use Dream's established positive-IQ/Hilbert path. */
  settings.Put("Receiver", "inchansel",
               state.iq_input_mode == DREAM_IQ_INPUT_USB
                   ? 4  /* CS_IQ_POS */
                   : (sample_rate == 24000 ? 6 : 10));
  settings.Put("Receiver", "filter", state.receive_filter);
#ifdef DREAM_CH32_WIDE_DRM
  /* Full positive 18 kHz channel: use a real I-Q projection, preserving the
     entire allocation without the narrow analytic/Hilbert input filter. */
  settings.Put("Receiver", "inchansel", 3); // CS_SUB_CHAN
#endif
  settings.Put("Receiver", "reverb", false);
  settings.Put("Receiver", "measurepsdalways", 0);
#ifdef DREAM_CH32_NATIVE_PROFILE
  if (const char *channel = std::getenv("IQ_INPUT_CHANNEL"))
    settings.Put("Receiver", "inchansel", std::atoi(channel));
  /* Replay a deliberately bounded acquisition search without changing live
     firmware defaults. Use DREAM's normal command settings and thresholds. */
  if (const char *center = std::getenv("IQ_ACQ_CENTER_HZ")) {
    settings.Put("command", "fracwincent", std::atoi(center));
    const char *width = std::getenv("IQ_ACQ_WIDTH_HZ");
    settings.Put("command", "fracwinsize", width ? std::atoi(width) : 1000);
  }
#endif
#if defined(DREAM_CH32H417) && defined(__riscv)
  if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(2);
#endif

  CDRMReceiver *receiver = nullptr;
  uint32_t process_calls = 0;
#ifndef DREAM_NO_EXCEPTIONS
  const char *stage = "construct";
#endif
#ifdef DREAM_CH32H417
  dream_ch32_allocator_set_phase(DREAM_ALLOC_RECEIVER_INIT);
#endif
#ifndef DREAM_NO_EXCEPTIONS
  try {
#endif
    receiver = construct_receiver(&settings);
#if defined(DREAM_CH32H417) && defined(__riscv)
    if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(3);
#endif
#ifndef DREAM_NO_EXCEPTIONS
    stage = "load-settings";
#endif
    receiver->LoadSettings();
#if defined(DREAM_CH32H417) && defined(__riscv)
    if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(4);
#endif
    /* The embedded fixture and the future hardware handoff are already on a
       stable 48 kHz sample clock; avoid a ratio-1 asynchronous resampler. */
    receiver->SetInputClockLocked(true);
#ifndef DREAM_NO_EXCEPTIONS
    stage = "init-receiver-mode";
#endif
    receiver->InitReceiverMode();
#if defined(DREAM_CH32H417) && defined(__riscv)
    if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(5);
#endif
#ifndef DREAM_NO_EXCEPTIONS
    stage = "set-start-mode";
#endif
    receiver->SetInStartMode();
#if defined(DREAM_CH32H417) && defined(__riscv)
    if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(6);
#endif
#ifndef DREAM_NO_EXCEPTIONS
    stage = "process";
#endif
#ifdef DREAM_CH32H417
    dream_ch32_allocator_set_phase(DREAM_ALLOC_ACQUISITION);
    const auto process_receiver = [&]() {
#if defined(__riscv)
      if (process_calls == 0 && dream_ch32_fixture_stage)
        dream_ch32_fixture_stage(8);
#endif
      dream_ch32_allocator_checkpoint before{};
      dream_ch32_allocator_checkpoint after{};
      dream_ch32_allocator_checkpoint_now(&before);
      receiver->process();
#if defined(__riscv)
      if (process_calls == 0 && dream_ch32_fixture_stage)
        dream_ch32_fixture_stage(9);
      if (process_calls == 100 && dream_ch32_fixture_stage)
        dream_ch32_fixture_stage(10);
#endif
      dream_ch32_allocator_checkpoint_now(&after);
      const size_t allocations =
          after.allocation_count - before.allocation_count;
      const size_t frees = after.free_count - before.free_count;
      const size_t failures =
          after.failed_allocations - before.failed_allocations;
      if (dream_ch32_allocator_checkpoint_is_quiet(&before)) {
        ++report->heap_quiet_process_calls;
      } else {
        ++report->heap_active_process_calls;
      }
      report->heap_max_allocations_per_process = static_cast<uint32_t>(
          std::max<size_t>(report->heap_max_allocations_per_process,
                           allocations));
      report->heap_max_frees_per_process = static_cast<uint32_t>(
          std::max<size_t>(report->heap_max_frees_per_process, frees));
      report->heap_failed_allocations += static_cast<uint32_t>(failures);
    };
#else
    const auto process_receiver = [&]() { receiver->process(); };
#endif
    uint32_t drain_calls = 0;
#if defined(DREAM_CH32H417) && defined(__riscv)
    if (dream_ch32_fixture_stage) dream_ch32_fixture_stage(7);
#endif
    if (state.equalized_source != nullptr) {
#ifdef ESP_PLATFORM
      constexpr size_t kMaxCells = kExternalOfdmMaxCarriers;
      dream_esp32_equalized_cell* const cells = externalEqualizedCells;
#else
      constexpr size_t kMaxCells = 2048;
      std::vector<dream_esp32_equalized_cell> cellStorage(kMaxCells);
      dream_esp32_equalized_cell* const cells = cellStorage.data();
#endif
      static_assert(sizeof(dream_esp32_equalized_cell) == 3 * sizeof(float),
                    "equalized-cell API must be three packed floats");
      dream_esp32_equalized_frame frame{};
      int source_rc = 0;
#ifdef ESP_PLATFORM
      uint64_t live_process_us = 0;
#endif
      while ((source_rc = state.equalized_source(
                  cells, kMaxCells, &frame,
                  state.equalized_source_context)) == 0) {
        if (frame.sample_rate != sample_rate || frame.cell_count == 0 ||
            frame.cell_count > kMaxCells ||
            !receiver->ConfigureExternalEqualized(frame.robustness_mode,
                                                   frame.spectrum_occupancy) ||
            !receiver->PushExternalEqualizedCells(
                reinterpret_cast<const float*>(cells), frame.cell_count,
                frame.symbol_id)) {
          ESP_LOGE(kTag,
                   "rejected equalized frame seq=%u rate=%u cells=%u mode=%u "
                   "occupancy=%u symbol=%d",
                   static_cast<unsigned>(frame.sequence),
                   static_cast<unsigned>(frame.sample_rate),
                   static_cast<unsigned>(frame.cell_count),
                   static_cast<unsigned>(frame.robustness_mode),
                   static_cast<unsigned>(frame.spectrum_occupancy),
                   static_cast<int>(frame.symbol_id));
          destroy_receiver(receiver);
          return -5;
        }
#ifdef ESP_PLATFORM
        const int64_t process_started_us = esp_timer_get_time();
#endif
        process_receiver();
#ifdef ESP_PLATFORM
        live_process_us += static_cast<uint64_t>(esp_timer_get_time() -
                                                 process_started_us);
#endif
        ++process_calls;
        if ((process_calls & 15u) == 0)
          publish_status(receiver);
        state.input_position += frame.cell_count;
#ifdef ESP_PLATFORM
        if ((process_calls & 255u) == 0) {
          ESP_LOGI(kTag,
                   "live equalized symbols=%u pcm=%u avg-process-us=%llu",
                   static_cast<unsigned>(process_calls),
                   static_cast<unsigned>(state.pcm_samples),
                   static_cast<unsigned long long>(live_process_us /
                                                   process_calls));
        }
#endif
#ifdef ESP_PLATFORM
        if ((process_calls & 31u) == 0)
          vTaskDelay(1);
#endif
      }
      if (source_rc < -1) {
        ESP_LOGE(kTag, "external equalized source failed rc=%d", source_rc);
        destroy_receiver(receiver);
        return -6;
      }
      state.input_exhausted = true;
    } else if (state.ofdm_source != nullptr) {
#ifdef ESP_PLATFORM
      constexpr size_t kMaxCarriers = kExternalOfdmMaxCarriers;
      int16_t* const carriers = externalOfdmCarriers;
#else
      constexpr size_t kMaxCarriers = 2048;
      std::vector<int16_t> carrierStorage(2 * kMaxCarriers);
      int16_t* const carriers = carrierStorage.data();
#endif
      dream_esp32_ofdm_frame frame{};
      int source_rc = 0;
#ifdef ESP_PLATFORM
      uint64_t live_process_us = 0;
#endif
      while ((source_rc = state.ofdm_source(carriers, kMaxCarriers,
                                            &frame,
                                            state.ofdm_source_context)) == 0) {
        if (frame.sample_rate != sample_rate || frame.carrier_count == 0 ||
            frame.carrier_count > kMaxCarriers ||
            !receiver->ConfigureExternalOFDM(frame.robustness_mode,
                                             frame.spectrum_occupancy) ||
            !receiver->PushExternalOFDMSymbol(carriers,
                                              frame.carrier_count,
                                              frame.time_correction)) {
          ESP_LOGE(kTag,
                   "rejected OFDM frame seq=%u rate=%u carriers=%u mode=%u "
                   "occupancy=%u",
                   static_cast<unsigned>(frame.sequence),
                   static_cast<unsigned>(frame.sample_rate),
                   static_cast<unsigned>(frame.carrier_count),
                   static_cast<unsigned>(frame.robustness_mode),
                   static_cast<unsigned>(frame.spectrum_occupancy));
          destroy_receiver(receiver);
          return -5;
        }
#ifdef ESP_PLATFORM
        const int64_t process_started_us = esp_timer_get_time();
#endif
        process_receiver();
#ifdef ESP_PLATFORM
        live_process_us += static_cast<uint64_t>(esp_timer_get_time() -
                                                 process_started_us);
#endif
        ++process_calls;
        if ((process_calls & 15u) == 0)
          publish_status(receiver);
        state.input_position += frame.carrier_count;
#ifdef ESP_PLATFORM
        if ((process_calls & 255u) == 0) {
          ESP_LOGI(kTag,
                   "live processing symbols=%u pcm=%u avg-process-us=%llu",
                   static_cast<unsigned>(process_calls),
                   static_cast<unsigned>(state.pcm_samples),
                   static_cast<unsigned long long>(live_process_us /
                                                   process_calls));
        }
#endif
#ifdef ESP_PLATFORM
        if ((process_calls & 31u) == 0)
          vTaskDelay(1);
#endif
      }
      if (source_rc < -1) {
        ESP_LOGE(kTag, "external OFDM source failed rc=%d", source_rc);
        destroy_receiver(receiver);
        return -6;
      }
      state.input_exhausted = true;
    } else {
#ifdef DREAM_CH32_NATIVE_PROFILE
      /* Host memory profiling needs enough empty calls to flush transfer
         buffers, not the long real-time/audio teardown grace period. */
      const uint32_t kDrainProcessCalls = 32;
#else
#if defined(DREAM_CH32H417) && defined(__riscv)
      const uint32_t kDrainProcessCalls = dream_ch32_fixture_drain_limit
          ? dream_ch32_fixture_drain_limit() : 512;
#else
      const uint32_t kDrainProcessCalls = 512;
#endif
#endif
      while ((state.live_source != nullptr || process_calls < 10000) &&
             (!state.input_exhausted || drain_calls < kDrainProcessCalls)) {
        process_receiver();
        ++process_calls;
        if ((process_calls & 15u) == 0)
          publish_status(receiver);
#ifdef ESP_PLATFORM
        if ((process_calls & 31u) == 0)
          vTaskDelay(1);
#endif
        if (state.input_exhausted)
          ++drain_calls;
      }
    }
    publish_status(receiver);
    /* The final audio superframe can still be executing on core 1 after the
       IQ source is exhausted.  Make fixture completion and hardware teardown
       deterministic without serialising the steady-state pipeline. */
#ifdef DREAM_ESP32_DUAL_CORE_AUDIO
    receiver->FlushAsyncAudio();
#endif
    dream_esp32_profile_dump();
    const CParameter *parameters = receiver->GetParameters();
    report->utc_year = static_cast<uint16_t>(parameters->iYear);
    report->utc_month = static_cast<uint8_t>(parameters->iMonth);
    report->utc_day = static_cast<uint8_t>(parameters->iDay);
    report->utc_hour = static_cast<uint8_t>(parameters->iUTCHour);
    report->utc_minute = static_cast<uint8_t>(parameters->iUTCMin);
    report->utc_valid = parameters->iYear != 0 || parameters->iMonth != 0 ||
                        parameters->iDay != 0 || parameters->iUTCHour != 0 ||
                        parameters->iUTCMin != 0;
    CDataDecoder *data_decoder = receiver->GetDataDecoder();
    report->journaline_service =
        data_decoder->GetAppType() == CDataDecoder::AT_JOURNALINE;
    if (report->journaline_service) {
      CNews root_news;
      data_decoder->GetNews(0, root_news);
      report->journaline_items =
          static_cast<uint16_t>(std::min(root_news.vecItem.Size(), 65535));
      report->journaline_valid = !root_news.sTitle.empty() ||
                                  report->journaline_items != 0;
      std::strncpy(report->journaline_title, root_news.sTitle.c_str(),
                   sizeof(report->journaline_title) - 1);
      if (report->journaline_items != 0) {
        std::strncpy(report->journaline_first_item,
                     root_news.vecItem[0].sText.c_str(),
                     sizeof(report->journaline_first_item) - 1);
      }
    }
    receiver->CloseSoundInterfaces();
    destroy_receiver(receiver);
#ifndef DREAM_NO_EXCEPTIONS
  } catch (const CGenErr &error) {
    ESP_LOGE(kTag, "exception stage=%s CGenErr=%s", stage,
             error.strError.c_str());
    if (receiver != nullptr)
      destroy_receiver(receiver);
    return -2;
  } catch (const CInitErr &error) {
    ESP_LOGE(kTag, "exception stage=%s CInitErr=%d", stage,
             static_cast<int>(error.eErrType));
    if (receiver != nullptr)
      destroy_receiver(receiver);
    return -2;
  } catch (const std::exception &error) {
    ESP_LOGE(kTag, "exception stage=%s std=%s", stage, error.what());
    if (receiver != nullptr)
      destroy_receiver(receiver);
    return -2;
  } catch (...) {
    ESP_LOGE(kTag, "exception stage=%s unknown", stage);
    if (receiver != nullptr)
      destroy_receiver(receiver);
    return -2;
  }
#endif

  report->pcm_hash = state.pcm_hash;
  report->input_complex_samples = static_cast<uint32_t>(state.input_position);
  report->pcm_samples = state.pcm_samples;
  report->pcm_nonzero_samples = state.pcm_nonzero_samples;
  report->pcm_peak_abs = state.pcm_peak_abs;
  report->sample_rate = state.output_rate;
  report->channels = state.pcm_samples == 0 ? 0 : 2;
  report->process_calls = process_calls;
  report->pcm_sink_errors = state.pcm_sink_errors;
  if (state.pcm_samples == 0)
    return -3;
  return state.pcm_sink_errors == 0 ? 0 : -4;
}

extern "C" int dream_esp32_decode_cs8(const uint8_t *iq, size_t iq_bytes,
                                       uint32_t sample_rate,
                                       dream_esp32_report *report) {
  if (iq == nullptr || report == nullptr || iq_bytes == 0 ||
      (iq_bytes & 1u) != 0 || (sample_rate != 24000 && sample_rate != 48000))
    return -1;
  state = {};
  state.iq = iq;
  state.iq_bytes = iq_bytes;
  return decode(sample_rate, report);
}

extern "C" int dream_esp32_decode_live_s16(dream_esp32_iq_source_fn source,
                                             void *source_context,
                                             uint32_t sample_rate,
                                             dream_esp32_report *report) {
  return dream_esp32_decode_live_s16_profile(
      source, source_context, sample_rate, DREAM_IQ_INPUT_ZERO_IF, 0, report);
}

extern "C" int dream_esp32_decode_live_s16_profile(
    dream_esp32_iq_source_fn source, void *source_context,
    uint32_t sample_rate, dream_esp32_iq_input_mode input_mode,
    int receive_filter, dream_esp32_report *report) {
  if (source == nullptr || report == nullptr ||
      (sample_rate != 24000 && sample_rate != 48000) ||
      (input_mode != DREAM_IQ_INPUT_ZERO_IF &&
       input_mode != DREAM_IQ_INPUT_USB))
    return -1;
  state = {};
  state.live_source = source;
  state.live_source_context = source_context;
  state.iq_input_mode = input_mode;
  state.receive_filter = receive_filter != 0;
  return decode(sample_rate, report);
}

extern "C" int dream_esp32_decode_live_ofdm(
    dream_esp32_ofdm_source_fn source, void *source_context,
    uint32_t sample_rate, dream_esp32_report *report) {
  if (source == nullptr || report == nullptr ||
      (sample_rate != 24000 && sample_rate != 48000))
    return -1;
  state = {};
  state.ofdm_source = source;
  state.ofdm_source_context = source_context;
  return decode(sample_rate, report);
}

extern "C" int dream_esp32_decode_live_equalized(
    dream_esp32_equalized_source_fn source, void *source_context,
    uint32_t sample_rate, dream_esp32_report *report) {
  if (source == nullptr || report == nullptr ||
      (sample_rate != 24000 && sample_rate != 48000))
    return -1;
  state = {};
  state.equalized_source = source;
  state.equalized_source_context = source_context;
  return decode(sample_rate, report);
}
