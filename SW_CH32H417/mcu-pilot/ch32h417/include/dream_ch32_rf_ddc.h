#ifndef DREAM_CH32_RF_DDC_H
#define DREAM_CH32_RF_DDC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Keep the CH32H417 defaults overridable so boards with a slower ADC can
   retain the identical 250 ksps CIC output and 48 ksps FIR resampler. */
#ifndef DREAM_CH32_RF_ADC_SAMPLE_RATE
#define DREAM_CH32_RF_ADC_SAMPLE_RATE 5000000u
#endif
#ifndef DREAM_CH32_RF_IQ_SAMPLE_RATE
#define DREAM_CH32_RF_IQ_SAMPLE_RATE 48000u
#endif
#ifndef DREAM_CH32_RF_CIC_DECIMATION
#define DREAM_CH32_RF_CIC_DECIMATION 20u
#endif
#ifndef DREAM_CH32_RF_INPUT_STRIDE
#define DREAM_CH32_RF_INPUT_STRIDE 1u
#endif
#ifndef DREAM_CH32_RF_DMA_BLOCK_SAMPLES
#define DREAM_CH32_RF_DMA_BLOCK_SAMPLES 2000u
#endif
#ifndef DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK
#define DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK 20u
#endif
#ifndef DREAM_CH32_RF_HISTORY_SIZE
#define DREAM_CH32_RF_HISTORY_SIZE 64u
#endif
#ifndef DREAM_CH32_RF_CHANNEL_HISTORY_SIZE
#define DREAM_CH32_RF_CHANNEL_HISTORY_SIZE 128u
#endif
#ifndef DREAM_CH32_RF_PREFILTER_FRACTION_BITS
#define DREAM_CH32_RF_PREFILTER_FRACTION_BITS 2u
#endif

enum {
  /* Pune's usual allocation: flat through 9 kHz from the 778 kHz USB edge. */
  DREAM_CH32_RF_CHANNEL_NARROW_9K = 0u,
  /* Afternoon allocation: flat through 12 kHz while rejecting 792 kHz. */
  DREAM_CH32_RF_CHANNEL_WIDE_12K_USB = 1u,
  DREAM_CH32_RF_CHANNEL_FULL_18K_USB = 2u,
};

typedef struct {
  uint32_t phase;
  uint32_t phase_increment;
  uint32_t integrator_i[3];
  uint32_t integrator_q[3];
  uint32_t comb_i[3];
  uint32_t comb_q[3];
  /* One aligned word supplies both FIR channels: I in the low half and Q in
     the high half. This keeps the tap loop to one history load. */
  uint32_t history_iq[DREAM_CH32_RF_HISTORY_SIZE];
  uint32_t intermediate_index;
  uint32_t output_base;
  /* Fixed 48 ksps channel-selection FIR state.  A power-of-two packed I/Q
     ring makes the strong adjacent-AM rejection allocation-free and keeps
     both channels behind one history load. */
  uint32_t channel_history_iq[DREAM_CH32_RF_CHANNEL_HISTORY_SIZE];
  uint32_t channel_index;
  /* Lifetime saturation counters identify gain-stage overload separately
     from ADC clipping. Each counter counts clipped I or Q components. */
  uint32_t cic_clip_samples;
  uint32_t resampler_clip_samples;
  uint32_t output_clip_samples;
  uint8_t output_phase;
  uint8_t invert_q;
  uint8_t channel_profile;
  uint8_t reserved;
  /* The stride-2 high-pass decimator needs the final odd ADC sample of the
     preceding DMA bank to filter the next bank's first even sample. */
  uint16_t previous_adc_sample;
  /* Causal 17-tap anti-alias FIR for the filtered stride-8 path. */
  uint16_t prefilter_history[16];
} dream_ch32_rf_ddc;

/* Initialize the configured real-RF to 48 ksps complex-I/Q converter.
   tune_hz must remain below half DREAM_CH32_RF_ADC_SAMPLE_RATE. State and
   processing are allocation-free. */
int dream_ch32_rf_ddc_init(dream_ch32_rf_ddc *state, uint32_t tune_hz,
                           int invert_q);

/* Retune without disturbing CIC/FIR histories. This is intended for a stopped
   ADC or a deliberate channel hop; a live retune naturally has a transient. */
int dream_ch32_rf_ddc_set_frequency(dream_ch32_rf_ddc *state,
                                    uint32_t tune_hz);

/* Switch the final 48-ksps channel filter without disturbing the NCO, CIC,
   or rational-resampler timing. The short channel history is cleared so one
   output is never assembled from samples filtered under two profiles. */
int dream_ch32_rf_ddc_set_channel_profile(dream_ch32_rf_ddc *state,
                                          uint32_t profile);

/* Process right-aligned 12-bit offset-binary ADC samples. sample_count must be
   a multiple of INPUT_STRIDE * CIC_DECIMATION. Stride 2 applies a three-tap
   high-pass before decimation, retaining the upper-Nyquist 778 kHz channel
   while attenuating its lower-band image. Stride 8 uses a 17-tap RF filter
   when DREAM_CH32_RF_PREFILTER_8X is set; otherwise it requires analog
   preselection.
   One configured DMA bank produces
   no more than DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK interleaved I/Q pairs. */
size_t dream_ch32_rf_ddc_process(dream_ch32_rf_ddc *state,
                                 const uint16_t *__restrict adc_samples,
                                 size_t sample_count,
                                 int16_t *__restrict iq_output,
                                 size_t output_capacity_pairs);

/* Cross-core split, stage 1 (V3F image): the NCO mixer, optional CIC, and
   rational resampler only. Emits the same 48 ksps pre-channel-filter pairs in
   the same order that dream_ch32_rf_ddc_process would feed its channel
   filter, so shipping these pairs over a shared-SRAM ring and running
   dream_ch32_rf_ddc_channel_filter on another core is bit-identical to the
   monolithic path. The channel-filter fields of the state are ignored. */
size_t dream_ch32_rf_ddc_process_frontend(
    dream_ch32_rf_ddc *state, const uint16_t *__restrict adc_samples,
    size_t sample_count, int16_t *__restrict iq_output,
    size_t output_capacity_pairs);

/* Cross-core split, stage 2 (V5F image): the fixed 48 ksps channel-selection
   FIR over pair_count interleaved I/Q pairs from
   dream_ch32_rf_ddc_process_frontend. Uses only the channel-profile state of
   *state; pair_count must not exceed
   DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK. Output is bit-identical to the
   monolithic dream_ch32_rf_ddc_process. */
void dream_ch32_rf_ddc_channel_filter(dream_ch32_rf_ddc *state,
                                      const int16_t *__restrict iq_input,
                                      size_t pair_count,
                                      int16_t *__restrict iq_output);

#ifdef __cplusplus
}
#endif

#endif
