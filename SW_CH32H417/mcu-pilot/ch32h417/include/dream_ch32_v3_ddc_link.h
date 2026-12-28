#ifndef DREAM_CH32_V3_DDC_LINK_H
#define DREAM_CH32_V3_DDC_LINK_H

/* Cross-core contract between the V3F DDC front-end image and the V5F
   receiver. Both images independently reference these fixed addresses inside
   the native RAM_CODE bank. Linker assertions keep both CPUs' regions
   disjoint without reducing the DREAM heap. Aligned 32-bit mailbox/ring
   counters use acquire/release ordering; no atomic RMW or A extension is
   required on V3F. Neither CPU caches these shared SRAM locations. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Lower RAM_CODE holds V3F code/data/ring/stack; the upper 33280 bytes
   retain the V5F AAC context. ADC DMA instead uses SHARED at 0x20110100. */
#define DREAM_V3_DDC_TEXT_BASE 0x20100000u /* native V3F RAM_CODE, 13.25 KiB */
#define DREAM_V3_DDC_DATA_BASE 0x20103500u /* CPU-only data, 4 KiB */
#define DREAM_V3_DDC_RING_BASE 0x20104500u /* CPU-only I/Q ring, 8 KiB */
#define DREAM_V3_DDC_CTRL_BASE 0x20106500u /* control block, 128 B */
/* The next 128 B hold V3F ISR scratch/breadcrumbs. Packing these into the
   former control reserve exposes 4 KiB for one V5F codec allocation. */
#define DREAM_V3_DDC_CODEC_BASE 0x20106600u
#define DREAM_V3_DDC_CODEC_BYTES 4096u
#define DREAM_V3_DDC_CARVE_END 0x20107E00u /* V5F AAC context starts here */

#define DREAM_V3_DDC_RING_PAIRS 2048u /* 4 bytes/pair, 42.7 ms at 48 ksps */
#define DREAM_V3_DDC_RING_MASK (DREAM_V3_DDC_RING_PAIRS - 1u)

/* Control-block magic and layout version; the V5F refuses to consume until
   both match, so a stale or absent V3F image degrades loudly. */
#define DREAM_V3_DDC_MAGIC 0x33434443u /* "3DCC" */
#define DREAM_V3_DDC_VERSION 9u /* Packed ISR work/control; codec plan bank. */
#define DREAM_V3_DDC_FILTER_ALIAS17 1u

/* Capture is explicitly started by the V5F: the V3F boots first and must
   not fill the ring before the receiver exists (the boot race that starved
   the watchdog in the first split image). */
#define DREAM_V3_DDC_CMD_START 1u
#define DREAM_V3_DDC_CMD_STOP 2u

#define DREAM_V3_DDC_FAULT_ADC 1u
#define DREAM_V3_DDC_FAULT_RING 2u
#define DREAM_V3_DDC_FAULT_DEADLINE 4u

static inline uint32_t dream_v3_load_acquire(const volatile uint32_t *p) {
  return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static inline void dream_v3_store_release(volatile uint32_t *p, uint32_t value) {
  __atomic_store_n(p, value, __ATOMIC_RELEASE);
}

typedef struct {
  uint32_t magic;
  uint32_t version;
  /* Pair ring producer/consumer counts in pairs. Producer is V3F-only,
     consumer is V5F-only. */
  volatile uint32_t produced_pairs;
  volatile uint32_t consumed_pairs;
  /* Completed 800-sample front-end blocks; doubles as the V3F heartbeat the
     watchdog rule consumes. */
  volatile uint32_t completed_blocks;
  /* Capture command mailbox: the V5F writes command and bumps command_seq;
     the V3F executes and echoes seq into command_ack. */
  volatile uint32_t command;
  volatile uint32_t command_seq;
  volatile uint32_t command_ack;
  /* Front-end saturation counters mirroring the monolithic DDC fields. */
  volatile uint32_t cic_clip_samples;
  volatile uint32_t resampler_clip_samples;
  volatile uint32_t dropped_pairs;
  /* Retune mailbox: the V5F bumps request_seq after writing request_tune_hz;
     the V3F applies it and echoes seq into applied_seq. */
  volatile uint32_t request_tune_hz;
  volatile uint32_t request_seq;
  volatile uint32_t applied_seq;
  /* RF profile echo for telemetry: ADC rate / stride actually in use. */
  volatile uint32_t adc_sample_rate;
  volatile uint32_t input_stride;
  volatile uint32_t rf_filter_flags;
  volatile uint32_t cic_gain_shift;
  volatile uint32_t post_gain_shift;
  volatile uint32_t adc_range; /* min | max << 16, sparse 100-sample window */
  volatile uint32_t adc_bias;  /* mean | near-rail count << 16 */
  volatile uint32_t block_interval_cycles; /* V3F SysTick0, start to start */
  volatile uint32_t max_isr_cycles;
  volatile uint32_t faults;
  uint32_t reserved[2];
} dream_v3_ddc_control;

#ifdef __cplusplus
static_assert(sizeof(dream_v3_ddc_control) <= 128, "V3F control overlaps ISR work");
#else
_Static_assert(sizeof(dream_v3_ddc_control) <= 128, "V3F control overlaps ISR work");
#endif

#define DREAM_V3_DDC_CTRL \
  (*reinterpret_cast<dream_v3_ddc_control *>(DREAM_V3_DDC_CTRL_BASE))

/* C-side accessor (the V3F image is plain C). */
#ifdef __cplusplus
}
#define DREAM_V3_DDC_CTRL_C \
  ((dream_v3_ddc_control *)(DREAM_V3_DDC_CTRL_BASE))
#else
#define DREAM_V3_DDC_CTRL_C \
  ((dream_v3_ddc_control *)(DREAM_V3_DDC_CTRL_BASE))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* DREAM_CH32_V3_DDC_LINK_H */
