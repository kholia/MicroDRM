#ifndef DREAM_PILOT_H
#define DREAM_PILOT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint32_t crc32;
  uint32_t complex_samples;
  uint32_t duration_ms;
  uint32_t rms_q8;
  int16_t dc_i;
  int16_t dc_q;
  int16_t peak_abs;
} dream_iq_report;

typedef enum {
  DREAM_DRM_MODE_UNKNOWN = 0,
  DREAM_DRM_MODE_A = 1,
  DREAM_DRM_MODE_B = 2,
  DREAM_DRM_MODE_C = 3,
  DREAM_DRM_MODE_D = 4,
} dream_drm_mode;

typedef struct {
  dream_drm_mode mode;
  uint32_t analyzed_samples;
  uint32_t symbols_observed;
  uint32_t peak_metric_q20;
  uint32_t mean_metric_q20;
  uint16_t useful_samples;
  uint16_t guard_samples;
  uint16_t symbol_samples;
  uint16_t guard_start;
  uint16_t fft_start;
  uint16_t prominence_q8;
} dream_drm_sync_report;

enum { DREAM_DRM_MODE_A_FFT_SIZE = 1152 };

typedef struct {
  int32_t re;
  int32_t im;
} dream_complex_i32;

typedef struct {
  uint64_t first_symbol_hash;
  uint64_t all_symbols_hash;
  uint64_t peak_power;
  uint32_t symbols_transformed;
  uint16_t peak_bin;
} dream_drm_ofdm_report;

/* Interleaved signed 8-bit I,Q at sample_rate_hz. No allocation or FP used. */
int dream_iq_analyze_cs8(const uint8_t *bytes, size_t byte_count,
                         uint32_t sample_rate_hz, dream_iq_report *report);

/*
 * Acquire a DRM OFDM symbol boundary by cyclic-prefix correlation. The pilot
 * accepts zero-IF interleaved CS8 at 48 ksample/s and examines at most the
 * first four seconds. It uses fixed-size stack state, integer arithmetic, and
 * no allocator or DSP library.
 */
int dream_drm_cp_sync_cs8(const uint8_t *bytes, size_t byte_count,
                          uint32_t sample_rate_hz,
                          dream_drm_sync_report *report);

/* Same acquisition kernel for interleaved Q15 I,Q from the fixed front end. */
int dream_drm_cp_sync_q15(const int16_t *iq, size_t complex_samples,
                          uint32_t sample_rate_hz,
                          dream_drm_sync_report *report);

/*
 * Forward 1152-point Mode A FFT from an interleaved CS8 input window. Output
 * is unnormalized signed integer carrier data. The mixed-radix kernel uses no
 * allocation or floating point; bins must contain 1152 elements.
 */
int dream_drm_fft_1152_cs8(const uint8_t *bytes, size_t byte_count,
                           size_t sample_offset, dream_complex_i32 *bins,
                           size_t bin_count);

/* Transform consecutive Mode A symbols and return deterministic fingerprints. */
int dream_drm_ofdm_mode_a_cs8(const uint8_t *bytes, size_t byte_count,
                              const dream_drm_sync_report *sync,
                              uint32_t max_symbols,
                              dream_complex_i32 *workspace,
                              size_t workspace_count,
                              dream_drm_ofdm_report *report);

#ifdef __cplusplus
}
#endif

#endif
