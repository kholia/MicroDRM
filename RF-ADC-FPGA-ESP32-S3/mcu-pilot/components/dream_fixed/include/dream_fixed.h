#ifndef DREAM_FIXED_H
#define DREAM_FIXED_H

#include <stddef.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include "dsps_fir.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum {
  DREAM_Q15_INPUT_RATE = 192000,
  DREAM_Q15_OUTPUT_RATE = 48000,
  DREAM_Q15_DECIMATION = 4,
  DREAM_Q15_FIR_TAPS = 64,
  DREAM_Q15_MIX_PHASES = 192,
  DREAM_Q15_BLOCK_INPUT = 1024,
  DREAM_Q15_MODE_A_FFT_24K = 576,
  DREAM_Q15_MODE_A_FFT = 1152,
  DREAM_Q15_FFT_BRANCHES = 9,
  DREAM_Q15_FFT_RADIX2_24K = 64,
  DREAM_Q15_FFT_RADIX2 = 128,
  DREAM_Q15_TIMESYNC_MAX_TAPS = 88,
  DREAM_Q15_TIMESYNC_DECIMATION = 4,
  DREAM_Q15_TIMESYNC_BLOCK = 1024,
};

typedef struct {
  uint64_t input_complex_samples;
  uint64_t output_complex_samples;
  uint32_t saturated_samples;
  int32_t requested_offset_hz;
  int32_t actual_offset_hz;
  uint8_t output_shift;
  uint8_t accelerated;
} dream_q15_report;

typedef struct {
  uint16_t mix_phase;
  int16_t mix_step;
  uint8_t output_shift;
  uint8_t pending_count;
  uint8_t initialized;
  uint8_t accelerated;
  int16_t pending_i[DREAM_Q15_DECIMATION - 1];
  int16_t pending_q[DREAM_Q15_DECIMATION - 1];
  int16_t delay_i[DREAM_Q15_FIR_TAPS];
  int16_t delay_q[DREAM_Q15_FIR_TAPS];
  uint16_t delay_pos;
  int16_t mixed_i[DREAM_Q15_BLOCK_INPUT];
  int16_t mixed_q[DREAM_Q15_BLOCK_INPUT];
  int16_t filtered_i[DREAM_Q15_BLOCK_INPUT / DREAM_Q15_DECIMATION];
  int16_t filtered_q[DREAM_Q15_BLOCK_INPUT / DREAM_Q15_DECIMATION];
#ifdef ESP_PLATFORM
  fir_s16_t fir_i;
  fir_s16_t fir_q;
#endif
  dream_q15_report report;
} dream_q15_frontend;

typedef struct {
  uint16_t mix_phase;
  int16_t mix_step;
  uint8_t output_shift;
  uint8_t initialized;
  dream_q15_report report;
} dream_q15_mixer;

typedef struct {
  uint64_t output_hash;
  uint32_t input_complex_samples;
  uint32_t output_complex_samples;
  uint32_t saturated_samples;
  uint8_t accelerated;
} dream_q15_selftest_report;

typedef struct {
  uint64_t output_hash;
  uint16_t peak_abs;
  uint8_t accelerated;
} dream_q15_fft128_report;

typedef enum {
  DREAM_Q15_FFT_KERNEL_NONE = 0,
  DREAM_Q15_FFT_KERNEL_SCALAR = 1,
  DREAM_Q15_FFT_KERNEL_ANSI = 2,
  DREAM_Q15_FFT_KERNEL_ARP4 = 3,
  DREAM_Q15_FFT_KERNEL_ARP4_REV1_REPAIR = 4,
  DREAM_Q15_FFT_KERNEL_AES3 = 5,
} dream_q15_fft_kernel;

typedef struct {
  int16_t branches[DREAM_Q15_FFT_BRANCHES]
                  [2 * DREAM_Q15_FFT_RADIX2] __attribute__((aligned(64)));
  int16_t fft_table[DREAM_Q15_FFT_RADIX2] __attribute__((aligned(64)));
  int32_t fft_twiddle[DREAM_Q15_FFT_RADIX2 / 2][2];
  int32_t cross_step[DREAM_Q15_FFT_BRANCHES][2];
  int32_t root9[DREAM_Q15_FFT_BRANCHES][DREAM_Q15_FFT_BRANCHES][2];
  uint16_t chip_revision;
  uint16_t kernel_selftest_max_error;
  uint16_t fft_size;
  uint16_t radix2_size;
  uint8_t initialized;
  uint8_t accelerated;
  uint8_t kernel;
} dream_q15_fft1152;

typedef struct {
  uint64_t output_hash;
  uint16_t peak_bin;
  uint16_t peak_abs;
  uint16_t max_spur_abs;
  uint16_t kernel_selftest_max_error;
  uint8_t kernel;
  uint8_t accelerated;
} dream_q15_fft1152_report;

typedef struct {
  int16_t coefficients_r[DREAM_Q15_TIMESYNC_MAX_TAPS]
      __attribute__((aligned(16)));
  int16_t coefficients_i[DREAM_Q15_TIMESYNC_MAX_TAPS]
      __attribute__((aligned(16)));
  int16_t delay_rr[DREAM_Q15_TIMESYNC_MAX_TAPS];
  int16_t delay_qi[DREAM_Q15_TIMESYNC_MAX_TAPS];
  int16_t delay_iq[DREAM_Q15_TIMESYNC_MAX_TAPS];
  int16_t delay_ri[DREAM_Q15_TIMESYNC_MAX_TAPS];
  int16_t input_i[DREAM_Q15_TIMESYNC_BLOCK];
  int16_t input_q[DREAM_Q15_TIMESYNC_BLOCK];
  int16_t output_rr[DREAM_Q15_TIMESYNC_BLOCK /
                    DREAM_Q15_TIMESYNC_DECIMATION];
  int16_t output_qi[DREAM_Q15_TIMESYNC_BLOCK /
                    DREAM_Q15_TIMESYNC_DECIMATION];
  int16_t output_iq[DREAM_Q15_TIMESYNC_BLOCK /
                    DREAM_Q15_TIMESYNC_DECIMATION];
  int16_t output_ri[DREAM_Q15_TIMESYNC_BLOCK /
                    DREAM_Q15_TIMESYNC_DECIMATION];
  uint16_t delay_pos;
  uint8_t taps;
  uint8_t pending_count;
  uint8_t initialized;
  uint8_t accelerated;
#ifdef ESP_PLATFORM
  fir_s16_t fir_rr;
  fir_s16_t fir_qi;
  fir_s16_t fir_iq;
  fir_s16_t fir_ri;
#endif
} dream_q15_timesync_fir;

/*
 * Initialize a fixed-point complex front end. offset_hz is quantized to the
 * 1 kHz NCO grid; 4,999.82 Hz therefore becomes exactly 5,000 Hz. The
 * residual is comfortably inside Dream's frequency-acquisition range.
 * output_shift is a post-FIR power-of-two gain in the range 0..4.
 */
int dream_q15_frontend_init(dream_q15_frontend *frontend, int32_t offset_hz,
                            uint8_t output_shift);

/* Release ESP-DSP-owned aligned state. Safe after a successful init. */
void dream_q15_frontend_deinit(dream_q15_frontend *frontend);

/*
 * Mix interleaved complex S16 IQ to zero IF and decimate 192 -> 48 ksample/s.
 * Arbitrary input chunk boundaries are supported. Returns the number of
 * complex output samples, or a negative error code. No samples are consumed
 * when output_capacity is too small.
 */
int32_t dream_q15_frontend_process(dream_q15_frontend *frontend,
                                   const int16_t *input_iq,
                                   size_t input_complex_samples,
                                   int16_t *output_iq,
                                   size_t output_capacity);

void dream_q15_frontend_get_report(const dream_q15_frontend *frontend,
                                    dream_q15_report *report);

/* Complex Q15 frequency shift without filtering or rate conversion.  This is
 * the low-cost path when SpyServer has already decimated IQ to 48 ksample/s. */
int dream_q15_mixer_init(dream_q15_mixer *mixer, uint32_t input_rate,
                         int32_t offset_hz, uint8_t output_shift);
int32_t dream_q15_mixer_process(dream_q15_mixer *mixer,
                                const int16_t *input_iq,
                                size_t input_complex_samples,
                                int16_t *output_iq, size_t output_capacity);
void dream_q15_mixer_get_report(const dream_q15_mixer *mixer,
                                dream_q15_report *report);

/* Deterministic scalar/P4-kernel equivalence and smoke benchmark workload. */
int dream_q15_frontend_selftest(dream_q15_selftest_report *report);

/* Test the radix-2 Q15 primitive used by each branch of a 9x128 Mode-A FFT. */
int dream_q15_fft128_selftest(dream_q15_fft128_report *report);

/*
 * Normalized forward Mode-A FFTs. The 48 ksample/s 1152-point transform uses
 * nine 128-point branches; the 24 ksample/s 576-point transform uses nine
 * 64-point branches. Both dispatch the radix-2 branches to ESP-DSP SIMD on P4
 * and finish with a fixed 9-point outer DFT. iq is interleaved complex Q15 and
 * is replaced in-place by FFT(input) / N.
 */
int dream_q15_fft1152_init(dream_q15_fft1152 *fft);
int dream_q15_fft576_init(dream_q15_fft1152 *fft);
void dream_q15_fft1152_deinit(dream_q15_fft1152 *fft);
int dream_q15_fft1152_process(dream_q15_fft1152 *fft, int16_t *iq);
int dream_q15_fft1152_selftest(dream_q15_fft1152_report *report);
int dream_q15_fft576_selftest(dream_q15_fft1152_report *report);
const char *dream_q15_fft_kernel_name(uint8_t kernel);

/* Complex Q15 band-pass FIR and decimate-by-four used only by time sync. */
int dream_q15_timesync_fir_init(dream_q15_timesync_fir *fir,
                                const float *coefficients_r,
                                const float *coefficients_i, size_t taps);
void dream_q15_timesync_fir_deinit(dream_q15_timesync_fir *fir);
int32_t dream_q15_timesync_fir_process(dream_q15_timesync_fir *fir,
                                       const int16_t *input_iq,
                                       size_t input_complex_samples,
                                       int32_t *output_iq,
                                       size_t output_capacity);

#ifdef __cplusplus
}
#endif

#endif
