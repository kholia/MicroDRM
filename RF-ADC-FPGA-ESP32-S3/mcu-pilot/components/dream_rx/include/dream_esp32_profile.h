#ifndef DREAM_ESP32_PROFILE_H
#define DREAM_ESP32_PROFILE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  DREAM_PROFILE_INPUT,
  DREAM_PROFILE_INPUT_RESAMPLE,
  DREAM_PROFILE_FREQ_SYNC,
  DREAM_PROFILE_TIME_SYNC,
  DREAM_PROFILE_OFDM_FFT,
  DREAM_PROFILE_PILOT_SYNC,
  DREAM_PROFILE_CHANNEL_ESTIMATION,
  DREAM_PROFILE_CELL_DEMAP,
  DREAM_PROFILE_CHANNEL_DECODE,
  DREAM_PROFILE_SPLIT,
  DREAM_PROFILE_UTILIZE,
  DREAM_PROFILE_AUDIO_DECODE,
  DREAM_PROFILE_OUTPUT,
  /* The entries above are mutually exclusive receiver stages, apart from
     AUDIO_DECODE which runs concurrently on the second core. Entries below
     are diagnostic subdivisions and must not be added to exclusive_total. */
  DREAM_PROFILE_EXCLUSIVE_STAGE_COUNT,
  DREAM_PROFILE_FEC_METRIC = DREAM_PROFILE_EXCLUSIVE_STAGE_COUNT,
  DREAM_PROFILE_FEC_DEINTERLEAVE,
  DREAM_PROFILE_FEC_VITERBI,
  DREAM_PROFILE_FEC_REENCODE,
  DREAM_PROFILE_CHAN_TIME_INTERPOLATE,
  DREAM_PROFILE_CHAN_TIME_TRACK,
  DREAM_PROFILE_CHAN_FREQ_INTERPOLATE,
  DREAM_PROFILE_CHAN_EQUALIZE,
  DREAM_PROFILE_CHAN_SNR_STATS,
  DREAM_PROFILE_AUDIO_MODULE,
  DREAM_PROFILE_XHE_CODEC,
  DREAM_PROFILE_AUDIO_POST,
  /* DecodeDRM sub-stages outside the CMLC decoder: the MSC symbol
     de-interleaver, the MSC demultiplexer, and one-time graph Init
     (allocation plus interleaver table generation). A live capture showed a
     35M-cycle fac-sdc-msc burst with every fec-* sub-stage under 5M, so the
     remaining interior needs its own counters. */
  DREAM_PROFILE_MSC_INTERLEAVER,
  DREAM_PROFILE_MSC_DEMUX,
  DREAM_PROFILE_GRAPH_INIT,
  /* Subdivisions of blocking input/output, not extra compute stages. */
  DREAM_PROFILE_RF_INPUT_WAIT,
  DREAM_PROFILE_PCM_WAIT,
  DREAM_PROFILE_STAGE_COUNT
} dream_esp32_profile_stage;

/* IO fault snapshots use stage + 1 (zero is idle). These subdivisions
   distinguish the block decoder interrupted inside CHANNEL_DECODE. */
enum {
  DREAM_PROFILE_ACTIVE_FAC = DREAM_PROFILE_STAGE_COUNT + 1,
  DREAM_PROFILE_ACTIVE_SDC,
  DREAM_PROFILE_ACTIVE_MSC
};

typedef struct {
  uint64_t elapsed_us;
  uint64_t cycles;
  uint64_t instructions;
  uint32_t calls;
  uint32_t max_cycles;
} dream_profile_stats;

typedef struct {
  uint32_t cycles;
  uint32_t instructions;
} dream_profile_sample;

void dream_esp32_profile_reset(void);
void dream_esp32_profile_add(dream_esp32_profile_stage stage, int64_t us);
void dream_profile_add_counters(dream_esp32_profile_stage stage,
                                uint32_t cycles, uint32_t instructions);
void dream_profile_get_stats(dream_esp32_profile_stage stage,
                             dream_profile_stats *stats);
void dream_esp32_profile_dump(void);

#if defined(DREAM_CH32H417) && defined(__riscv)
static inline dream_profile_sample dream_profile_now(void) {
  dream_profile_sample sample;
  __asm__ volatile("csrr %0, cycle" : "=r"(sample.cycles));
  __asm__ volatile("csrr %0, instret" : "=r"(sample.instructions));
  return sample;
}

static inline void
dream_profile_commit(dream_esp32_profile_stage stage,
                     dream_profile_sample started) {
  const dream_profile_sample ended = dream_profile_now();
  /* Unsigned subtraction deliberately handles one 32-bit counter wrap. A
     measured region must remain shorter than one wrap (about 30 s at 144 MHz). */
  dream_profile_add_counters(stage, ended.cycles - started.cycles,
                             ended.instructions - started.instructions);
}
#elif defined(DREAM_STM32H743) && (defined(__arm__) || defined(__thumb__))
static inline dream_profile_sample dream_profile_now(void) {
  dream_profile_sample sample;
  /* DWT_CYCCNT. The board layer enables it before constructing DREAM. Keep
     this shared header independent of the STM32 CMSIS include hierarchy. */
  sample.cycles = *(volatile uint32_t *)UINT32_C(0xE0001004);
  sample.instructions = 0;
  return sample;
}

static inline void
dream_profile_commit(dream_esp32_profile_stage stage,
                     dream_profile_sample started) {
  const dream_profile_sample ended = dream_profile_now();
  /* Unsigned subtraction handles one counter wrap; every measured receiver
     stage is far shorter than CYCCNT's roughly 8.95-second wrap at 480 MHz. */
  dream_profile_add_counters(stage, ended.cycles - started.cycles, 0);
}
#elif defined(DREAM_CH32H417)
#if defined(DREAM_CH32_NATIVE_PROFILE) && defined(DREAM_CH32_HOST_TIMING)
/* Local replay timing is nanoseconds, not target cycles. */
uint32_t dream_ch32_native_profile_clock(void);
static inline dream_profile_sample dream_profile_now(void) {
  dream_profile_sample sample = {dream_ch32_native_profile_clock(), 0};
  return sample;
}
static inline void dream_profile_commit(dream_esp32_profile_stage stage,
                                        dream_profile_sample started) {
  dream_profile_add_counters(stage, dream_ch32_native_profile_clock() - started.cycles, 0);
}
#else
/* The native bounded-heap replay exercises the CH32 feature graph on the
   build host. Cycle counters are deliberately inert there; SRAM is the
   quantity under test and emitting RISC-V CSRs would make the graph
   impossible to execute. */
static inline dream_profile_sample dream_profile_now(void) {
  dream_profile_sample sample = {0, 0};
  return sample;
}

static inline void dream_profile_commit(dream_esp32_profile_stage stage,
                                        dream_profile_sample started) {
  (void)stage;
  (void)started;
}
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif
