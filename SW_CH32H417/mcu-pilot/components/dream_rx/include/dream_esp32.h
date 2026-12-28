#ifndef DREAM_ESP32_H
#define DREAM_ESP32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint64_t pcm_hash;
  uint32_t input_complex_samples;
  uint32_t pcm_samples;
  uint32_t pcm_nonzero_samples;
  uint32_t pcm_peak_abs;
  uint32_t sample_rate;
  uint32_t channels;
  uint32_t process_calls;
  uint32_t pcm_sink_errors;
  uint32_t heap_quiet_process_calls;
  uint32_t heap_active_process_calls;
  uint32_t heap_max_allocations_per_process;
  uint32_t heap_max_frees_per_process;
  uint32_t heap_failed_allocations;
  uint16_t utc_year;
  uint8_t utc_month;
  uint8_t utc_day;
  uint8_t utc_hour;
  uint8_t utc_minute;
  uint8_t utc_valid;
  uint8_t journaline_service;
  uint8_t journaline_valid;
  uint16_t journaline_items;
  char journaline_title[96];
  char journaline_first_item[160];
} dream_esp32_report;

enum {
  DREAM_EMBEDDED_MAX_SERVICES = 4,
  DREAM_EMBEDDED_SERVICE_LABEL_BYTES = 64,
  DREAM_EMBEDDED_JOURNALINE_ITEMS = 16,
  DREAM_EMBEDDED_JOURNALINE_TITLE_BYTES = 96,
  DREAM_EMBEDDED_JOURNALINE_TEXT_BYTES = 160,
};

/* Allocation-free receiver state shared by the MCU and Android front ends.
   Status values use Dream's ETypeRxStatus numbering. */
typedef struct {
  uint8_t active;
  uint8_t audio;
  uint8_t status;
  uint8_t reserved;
  uint32_t service_id;
  char label[DREAM_EMBEDDED_SERVICE_LABEL_BYTES];
} dream_esp32_service;

typedef struct {
  int32_t link;
  char text[DREAM_EMBEDDED_JOURNALINE_TEXT_BYTES];
} dream_esp32_journaline_item;

typedef struct {
  uint32_t sequence;
  float snr_db;
  float mer_db;
  float wmer_msc_db;
  float wmer_fac_db;
  uint8_t acquisition;
  uint8_t frame_sync;
  uint8_t time_sync;
  uint8_t fac;
  uint8_t sdc;
  uint8_t msc;
  int8_t selected_audio_service;
  uint32_t audio_superframes;
  uint32_t audio_good_superframes;
  uint32_t audio_access_units;
  uint32_t audio_correct_access_units;
  uint32_t audio_produced_samples;
  int32_t audio_last_decoder_error;
  uint32_t msc_deinterleaver_blocks;
  uint32_t msc_deinterleaver_cells;
  uint32_t msc_deinterleaver_resets;
  uint32_t msc_deinterleaver_pending_cells;
  uint32_t msc_stream_frame_cells;
  uint32_t msc_reset_push;
  uint32_t msc_reset_symbol_id;
  uint32_t msc_reset_frame_id;
  uint32_t msc_reset_cell_count;
  uint32_t msc_mlc_blocks;
  uint32_t msc_demux_blocks;
  uint32_t msc_audio_buffer_bits;
  uint32_t msc_audio_required_bits;
  uint8_t msc_payload_enabled;
  uint8_t acquisition_overlay_active;
  int8_t selected_data_service;
  dream_esp32_service services[DREAM_EMBEDDED_MAX_SERVICES];
  int32_t journaline_object_id;
  uint16_t journaline_item_count;
  uint8_t journaline_service;
  uint8_t journaline_valid;
  char journaline_title[DREAM_EMBEDDED_JOURNALINE_TITLE_BYTES];
  dream_esp32_journaline_item
      journaline_items[DREAM_EMBEDDED_JOURNALINE_ITEMS];
} dream_esp32_status;

typedef struct {
  uint32_t superframes;
  uint32_t good_superframes;
  uint32_t access_units;
  uint32_t correct_access_units;
  uint32_t produced_samples;
  int32_t last_decoder_error;
} dream_embedded_audio_debug_stats;

typedef struct {
  uint32_t deinterleaver_blocks;
  uint32_t deinterleaver_cells;
  uint32_t deinterleaver_resets;
  uint32_t deinterleaver_pending_cells;
  uint32_t stream_frame_cells;
  uint32_t reset_push;
  uint32_t reset_symbol_id;
  uint32_t reset_frame_id;
  uint32_t reset_cell_count;
  uint32_t mlc_blocks;
  uint32_t demux_blocks;
  uint32_t audio_buffer_bits;
  uint32_t audio_required_bits;
  uint8_t payload_enabled;
  uint8_t acquisition_overlay_active;
  uint8_t reserved[2];
} dream_embedded_msc_debug_stats;

/* Allocation-free cumulative audio-pipeline diagnostics.  Negative decoder
   errors are local sentinels: -1 means no AU has reached the codec yet and -2
   means the most recent superframe directory/header failed validation. */
void dream_embedded_audio_debug_snapshot(
    dream_embedded_audio_debug_stats *stats);
void dream_embedded_msc_debug_snapshot(dream_embedded_msc_debug_stats *stats);

typedef void (*dream_esp32_status_sink_fn)(const dream_esp32_status *status,
                                           void *context);

/**
 * Consume one block of interleaved signed-16-bit PCM produced by Dream.
 *
 * The callback runs synchronously on the receiver task.  It may block to
 * apply hardware backpressure (for example, while an I2S DMA queue drains).
 * Return zero on success or non-zero after a fatal output error.
 */
typedef int (*dream_esp32_pcm_sink_fn)(const int16_t *samples,
                                      size_t sample_count,
                                      uint32_t sample_rate,
                                      uint32_t channels,
                                      void *context);

/* Blocking live-IQ source. Fill exactly sample_count interleaved I/Q S16
   samples at the 24 or 48 ksample/s rate passed to the decoder. Return zero
   on success or non-zero to end the receiver cleanly. */
typedef int (*dream_esp32_iq_source_fn)(int16_t *samples,
                                       size_t sample_count,
                                       void *context);

typedef enum {
  /* Desired DRM channel is centered on complex zero IF. */
  DREAM_IQ_INPUT_ZERO_IF = 0,
  /* Tuner frequency is the lower channel edge; DRM occupies the upper side. */
  DREAM_IQ_INPUT_USB = 1,
} dream_esp32_iq_input_mode;

typedef struct {
  uint32_t sequence;
  uint32_t sample_rate;
  uint16_t carrier_count;
  uint8_t robustness_mode;
  uint8_t spectrum_occupancy;
  int16_t time_correction;
} dream_esp32_ofdm_frame;

/* Blocking split-receiver source. Fill interleaved Q15 complex carriers for
   exactly one synchronized time-domain/FFT symbol. The receiver retains DRM
   pilot/frame sync and every decoding stage after the FFT. */
typedef int (*dream_esp32_ofdm_source_fn)(int16_t *interleaved_carriers,
                                         size_t carrier_capacity,
                                         dream_esp32_ofdm_frame *frame,
                                         void *context);

typedef struct {
  float real;
  float imag;
  float channel;
} dream_esp32_equalized_cell;

typedef struct {
  uint32_t sequence;
  uint32_t sample_rate;
  uint16_t cell_count;
  uint8_t robustness_mode;
  uint8_t spectrum_occupancy;
  int16_t symbol_id;
} dream_esp32_equalized_frame;

/* Later split-receiver boundary. The host supplies equalized constellation
   cells and channel reliability; the MCU retains demapping and all FEC/source
   decoding. */
typedef int (*dream_esp32_equalized_source_fn)(
    dream_esp32_equalized_cell *cells, size_t cell_capacity,
    dream_esp32_equalized_frame *frame, void *context);

/* Register before calling dream_esp32_decode_cs8(). Pass NULL to restore the
   checksum-only sink used by the emulator acceptance firmware. */
void dream_esp32_set_pcm_sink(dream_esp32_pcm_sink_fn sink, void *context);

/* Receive periodic lock/SNR/service/Journaline snapshots from a running
   decoder. The callback runs synchronously on the receiver task. */
void dream_esp32_set_status_sink(dream_esp32_status_sink_fn sink,
                                 void *context);

/* Thread-safe requests consumed by the receiver task. Object zero is the
   Journaline root page; invalid service IDs are ignored. */
void dream_esp32_select_audio_service(int service);
void dream_esp32_request_journaline(int object_id);

/* Initialize and report the fixed xHE-AAC arena before other receiver state is
   constructed. On ESP targets configured with a static arena this storage is
   linker-placed in PSRAM, so decoder reacquisition cannot fragment it. */
int dream_esp32_reserve_xhe_arena(void);

/* Internal handoff used by the core-1 audio worker.  It deliberately has the
   same sample ordering as CSoundOutInterface::Write(), so the checksum pilot
   and a future I2S sink exercise the identical path. */
int dream_esp32_consume_pcm(const int16_t *samples, size_t sample_count,
                            uint32_t sample_rate, uint32_t channels);

int dream_esp32_decode_cs8(const uint8_t *iq, size_t iq_bytes,
                           uint32_t sample_rate,
                           dream_esp32_report *report);

/* Run the same persistent Dream receiver against a blocking live S16 source.
   The call normally remains active until source returns non-zero. */
int dream_esp32_decode_live_s16(dream_esp32_iq_source_fn source,
                                void *source_context,
                                uint32_t sample_rate,
                                dream_esp32_report *report);

/* Live-IQ variant for receivers such as DREAM Baby SDR that tune to the
   lower edge of a DRM channel.  The USB profile uses Dream's positive-IQ
   path; receive_filter enables Dream's occupancy-aware 9/18 kHz band-pass. */
int dream_esp32_decode_live_s16_profile(
    dream_esp32_iq_source_fn source, void *source_context,
    uint32_t sample_rate, dream_esp32_iq_input_mode input_mode,
    int receive_filter, dream_esp32_report *report);

int dream_esp32_decode_live_ofdm(dream_esp32_ofdm_source_fn source,
                                 void *source_context,
                                 uint32_t sample_rate,
                                 dream_esp32_report *report);

int dream_esp32_decode_live_equalized(
    dream_esp32_equalized_source_fn source, void *source_context,
    uint32_t sample_rate, dream_esp32_report *report);

#ifdef __cplusplus
}
#endif

#endif
