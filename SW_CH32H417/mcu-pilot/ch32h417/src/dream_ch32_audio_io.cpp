#include "dream_ch32_audio_io.h"
#ifdef DREAM_CH32_V3F_DDC
#include "dream_ch32_v3_ddc_link.h"
#endif

#include "dream_ch32_allocator.h"
#include "dream_ch32_banked_iq.h"
#include "dream_ch32_adc_dma.h"
#include "dream_ch32_rf_ddc.h"
#include "dream_esp32_profile.h"
#include "fdk_ch32_allocator.h"
#include "debug.h"
#include "ch32h417_iwdg.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern "C" {
volatile uint32_t dream_ch32_rx_stage = 0;
uint32_t dream_ch32_audio_burst_debug[12] = {};
}

extern "C" uint32_t _susrstack[];
extern "C" uint32_t _eusrstack[];

namespace {

constexpr uint32_t kIqSampleRate = 48000;
#ifdef DREAM_XHE_CODEC_FFMPEG
constexpr uint32_t kPcmSampleRate = DREAM_CH32_XHE_PCM_RATE;
#else
constexpr uint32_t kPcmSampleRate = 48000;
#endif
constexpr uint32_t kRfAdcSampleRate = DREAM_CH32_RF_ADC_SAMPLE_RATE;
constexpr size_t kAdcSamplesPerBank = DREAM_CH32_RF_DMA_BLOCK_SAMPLES;
constexpr uint32_t kAdcRateTimerHz = 100000u;
constexpr uint32_t kAdcRateWindowBlocks = 512u;
constexpr size_t kIqPrimaryPairs = 4096;
#if defined(DREAM_XHE_CODEC_FFMPEG) && defined(DREAM_CH32_V3F_DDC)
extern "C" uint32_t* dream_ch32_ffmpeg_rf_iq_spill(void);
constexpr size_t kIqSpillPairs = 4096;
uint32_t *const iq_spill = dream_ch32_ffmpeg_rf_iq_spill();
#elif defined(DREAM_XHE_CODEC_FFMPEG)
constexpr size_t kIqSpillPairs = 4096;
__attribute__((section(".iq_spill"), aligned(32)))
uint32_t iq_spill[kIqSpillPairs];
#else
constexpr size_t kIqSpillPairs = 0;
uint32_t *const iq_spill = nullptr;
#endif
constexpr size_t kIqRingPairs = kIqPrimaryPairs + kIqSpillPairs;
#if DREAM_CH32_PCM_I2S == 3
SPI_TypeDef *const pcm_i2s = SPI3;
constexpr uint8_t kPcmDmaRequest = 67;
#else
SPI_TypeDef *const pcm_i2s = SPI2;
constexpr uint8_t kPcmDmaRequest = 65;
#endif
constexpr size_t kPcmSamplesPerHalf = 2048;
constexpr size_t kPcmSamples = 2 * kPcmSamplesPerHalf;
constexpr uint32_t kStackCanary = UINT32_C(0x51a7c0de);
constexpr uint32_t kMinimumStackRunway = 1024;
constexpr uint32_t kPeripheralTimeoutCycles = 40000000u; /* 100 ms */
static_assert((kIqRingPairs & (kIqRingPairs - 1u)) == 0,
              "IQ ring must be a power of two");
static_assert((kAdcRateWindowBlocks & (kAdcRateWindowBlocks - 1u)) == 0,
              "ADC rate measurement window must be a power of two");

/* DMA and SPSC runway live in shared SRAM instead of consuming the V5F's
   latency-critical ITCM/DTCM. ADC interrupts occur once per 1,600 RF samples,
   never once per sample. */
__attribute__((section(".dma_buffers"), aligned(32)))
uint16_t adc_raw[2][kAdcSamplesPerBank];
__attribute__((section(".dma_buffers"), aligned(32)))
uint32_t iq_pairs[kIqPrimaryPairs];
__attribute__((section(".dma_buffers"), aligned(32)))
int16_t pcm_samples[kPcmSamples];
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
// Keep over 100 ms of queued mono PCM when admitting a native-rate
// 4096-frame AU. The larger bank fits in the compact codec's DTCM layout.
#if defined(DREAM_CH32_CODEC_ITCM)
constexpr size_t kDacPendingFast = 6144;
#else
constexpr size_t kDacPendingFast = 4096;
#endif
constexpr size_t kDacPendingTail = 3072;
constexpr size_t kDacPendingCapacity = kDacPendingFast + kDacPendingTail;
#if defined(DREAM_CH32_CODEC_ITCM)
__attribute__((section(".ffmpeg_audio_workspace_dtcm"), aligned(32)))
#else
__attribute__((section(".ffmpeg_audio_workspace"), aligned(32)))
#endif
int16_t dac_pending_fast[kDacPendingFast];
__attribute__((section(".audio_workspace"), aligned(32)))
int16_t dac_pending_tail[kDacPendingTail];
struct {
  // Only the producer and DMA5 handler access this queue. The producer
  // masks DMA5 while publishing; ADC DMA remains enabled throughout.
  volatile size_t samples;
  volatile size_t silence_samples;
  size_t read;
  uint32_t prime_adc_block;
  bool mono;
} dac_pending;
#endif


uint32_t *iq_span(uint32_t counter, size_t *available) {
  return dream_ch32_banked_iq_span<kIqPrimaryPairs, kIqSpillPairs>(
      counter, iq_pairs, iq_spill, available);
}

struct IoState {
  volatile uint32_t faults;
  volatile uint32_t first_fault;
  volatile uint32_t first_fault_adc_completed;
  volatile uint32_t adc_completed;
  volatile uint32_t adc_overruns;
  volatile uint32_t adc_raw_samples;
  volatile uint32_t adc_dma_detail;
  volatile uint32_t adc_first_block_ticks;
  uint16_t adc_window_start_tick;
  volatile uint32_t adc_window_ticks;
  volatile uint32_t adc_range;
  volatile uint32_t adc_bias;
  volatile uint32_t iq_i_range;
  volatile uint32_t iq_q_range;
  volatile uint32_t ddc_output_pairs;
  volatile uint32_t ddc_dropped_pairs;
  volatile uint32_t ddc_deadline_misses;
  volatile uint32_t ddc_max_block_cycles;
  volatile uint32_t ddc_total_cycles_lo;
  volatile uint32_t ddc_total_cycles_hi;
#ifdef DREAM_CH32_V3F_DDC
  /* V5F-local shadow of the cross-core ring consumer count. */
  uint32_t v3_consumed_pairs;
  uint32_t v3_drain_calls;
#endif
  int32_t init_result;
  volatile uint32_t iq_produced;
  volatile uint32_t iq_consumed;
  volatile uint32_t iq_waits;
  volatile uint32_t iq_max_queued;
  volatile uint32_t pcm_produced;
  volatile uint32_t pcm_completed;
  volatile uint32_t pcm_underruns;
  uint32_t pcm_last_dma_cycle;
  volatile uint32_t pcm_waits;
  volatile uint32_t pcm_max_queued;
  volatile uint32_t pcm_sample_count;
  volatile uint32_t max_iq_wait_cycles;
  volatile uint32_t max_pcm_wait_cycles;
  uint64_t cpu_last_active_cycles;
  uint32_t cpu_last_adc_completed;
  uint32_t pcm_fill;
  volatile uint8_t pcm_started;
  volatile uint8_t pcm_restart_pending;
  volatile uint8_t pcm_disabled;
  volatile uint8_t rf_started;
  uint8_t initialized;
  uint8_t health_initialized;
  uint8_t watchdog_started;
  dream_ch32_rf_ddc ddc;
  dream_ch32_audio_io_telemetry latched;
};

IoState io{};

__attribute__((always_inline)) inline uint32_t
atomic_load(const volatile uint32_t *value) {
  return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

__attribute__((always_inline)) inline void
atomic_store(volatile uint32_t *value, uint32_t next) {
  __atomic_store_n(value, next, __ATOMIC_RELEASE);
}

__attribute__((always_inline)) inline void latch_fault(uint32_t fault) {
  if (fault == DREAM_CH32_IO_FAULT_IQ_OVERRUN)
    io.latched.iq_overrun_stage = dream_ch32_rx_stage;
  uint32_t expected = 0;
  if (__atomic_compare_exchange_n(&io.first_fault, &expected, fault, false,
                                  __ATOMIC_RELAXED, __ATOMIC_RELAXED))
    io.first_fault_adc_completed = io.adc_completed;
  __atomic_fetch_or(&io.faults, fault, __ATOMIC_RELAXED);
}

inline uint32_t cycle_count() {
  uint32_t cycles;
  __asm volatile("csrr %0, cycle" : "=r"(cycles));
  return cycles;
}

inline uint32_t stack_pointer() {
  uint32_t sp;
  __asm volatile("mv %0, sp" : "=r"(sp));
  return sp;
}

#ifndef DREAM_CH32_V3F_DDC
volatile bool v5f_wait_armed;
volatile uint16_t v5f_wakeup_tick;
#endif

__attribute__((always_inline)) inline void mark_v5f_wakeup() {
#ifndef DREAM_CH32_V3F_DDC
  if (v5f_wait_armed) {
    v5f_wakeup_tick = static_cast<uint16_t>(TIM2->CNT);
    v5f_wait_armed = false;
  }
#endif
}

inline void wait_for_interrupt(dream_esp32_profile_stage stage) {
#ifdef DREAM_CH32_V3F_DDC
  // TIM2 is periodic in split mode, rather than a free-running timebase.
  const dream_profile_sample started = dream_profile_now();
  __WFI();
  dream_profile_commit(stage, started);
#else
  // V5F's cycle counter omits time with the clock gated. TIM2 runs across
  // WFI. Stop the idle span at interrupt entry, before handling the event.
  const uint16_t started = static_cast<uint16_t>(TIM2->CNT);
  v5f_wait_armed = true;
  __WFI();
  const bool woke = !v5f_wait_armed;
  v5f_wait_armed = false;
  const uint32_t ticks = woke ? static_cast<uint16_t>(v5f_wakeup_tick - started) : 0u;
  dream_profile_add_counters(stage, ticks * (SystemCoreClock / kAdcRateTimerHz), 0);
#endif
}

// Optional foreground service hook. Live builds use it to keep USB CDC moving
// while the synchronous decoder is blocked waiting for another ADC bank.
extern "C" void dream_ch32_audio_io_service(void);

bool wait_dma_state(DMA_Channel_TypeDef *channel, bool enabled,
                    uint32_t timeout = kPeripheralTimeoutCycles) {
  const uint32_t started = cycle_count();
  while (((channel->CFGR & DMA_CFGR1_EN) != 0) != enabled) {
    if (cycle_count() - started >= timeout)
      return false;
  }
  return true;
}

__attribute__((always_inline)) inline void stop_rf_capture_from_isr() {
  TIM3->CTLR1 &= static_cast<uint16_t>(~TIM_CEN);
  TIM2->CTLR1 &= static_cast<uint16_t>(~TIM_CEN);
  DMA1_Channel1->CFGR &= static_cast<uint16_t>(~DMA_CFGR1_EN);
  io.rf_started = 0;
}

bool start_rf_capture() {
  if (io.rf_started)
    return true;
#ifdef DREAM_CH32_V3F_DDC
  /* The V3F owns ADC1/TIM3/DMA1_Channel1 and waits for an explicit start
     command (it boots first and must not fill the ring before the receiver
     exists). Post START; first data arrives within a few block periods, and
     the TIM2 wake cadence covers the gap. */
  dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
  if (v3->magic != DREAM_V3_DDC_MAGIC || v3->version != DREAM_V3_DDC_VERSION) {
    latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
    return false;
  }
  v3->command = DREAM_V3_DDC_CMD_START;
  dream_v3_store_release(&v3->command_seq, v3->command_seq + 1u);
  io.rf_started = 1;
  return true;
#else
  /* Receiver construction must not burn the finite IQ-ring runway before
     DREAM can consume a single sample. */
  /* The first real 1,600-sample DMA bank has the same 800 us ownership
     window as every later bank. Execute one complete bank while ADC DMA is
     stopped so the mixer, FIR code and flash coefficients are warm, then
     restore the exact tuned DDC state before sampling begins. The cold first
     bank exceeded its window even though no steady-state cost was measured. */
  {
    const uint32_t tune_hz = io.latched.rf_tune_hz;
    const uint32_t channel_profile = io.ddc.channel_profile;
    const int invert_q = io.ddc.invert_q;
    alignas(4) int16_t warm_iq[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
    for (size_t i = 0; i < kAdcSamplesPerBank; ++i)
      adc_raw[0][i] = 2048u;
    (void)dream_ch32_rf_ddc_process(
        &io.ddc, adc_raw[0], kAdcSamplesPerBank, warm_iq,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    if (dream_ch32_rf_ddc_init(&io.ddc, tune_hz, invert_q) != 0 ||
        dream_ch32_rf_ddc_set_channel_profile(&io.ddc, channel_profile) != 0) {
      latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
      return false;
    }
  }
  DMA_Cmd(DMA1_Channel1, ENABLE);
  if (!wait_dma_state(DMA1_Channel1, true)) {
    latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
    return false;
  }
  io.rf_started = 1;
  TIM_SetCounter(TIM2, 0);
  TIM_Cmd(TIM2, ENABLE);
  TIM_Cmd(TIM3, ENABLE);
  return true;
#endif
}

__attribute__((always_inline)) inline void
update_max(volatile uint32_t *maximum, uint32_t value) {
  uint32_t previous = atomic_load(maximum);
  while (value > previous &&
         !__atomic_compare_exchange_n(maximum, &previous, value, false,
                                      __ATOMIC_RELAXED,
                                      __ATOMIC_RELAXED)) {
  }
}

void sample_adc_health(const uint16_t *samples, size_t count)
    __attribute__((unused));
void sample_adc_health(const uint16_t *samples, size_t count) {
  uint32_t minimum = 4095U;
  uint32_t maximum = 0U;
  uint32_t sum = 0U;
  uint32_t near_rail = 0U;
  for (size_t i = 0; i < count; ++i) {
    const uint32_t sample = samples[i] & 0x0fffU;
    if (sample < minimum) minimum = sample;
    if (sample > maximum) maximum = sample;
    sum += sample;
    near_rail += sample <= 16U || sample >= 4079U;
  }
  const uint32_t mean = count != 0U
      ? (sum + static_cast<uint32_t>(count / 2U)) / count : 0U;
  atomic_store(&io.adc_range, minimum | (maximum << 16));
  atomic_store(&io.adc_bias, mean | (near_rail << 16));
}

void sample_iq_health(const int16_t *samples, size_t pairs) {
  if (pairs == 0u)
    return;
  int32_t min_i = INT16_MAX;
  int32_t max_i = INT16_MIN;
  int32_t min_q = INT16_MAX;
  int32_t max_q = INT16_MIN;
  for (size_t i = 0; i < pairs; ++i) {
    const int32_t value_i = samples[2u * i];
    const int32_t value_q = samples[2u * i + 1u];
    if (value_i < min_i) min_i = value_i;
    if (value_i > max_i) max_i = value_i;
    if (value_q < min_q) min_q = value_q;
    if (value_q > max_q) max_q = value_q;
  }
  atomic_store(&io.iq_i_range,
      static_cast<uint16_t>(min_i) |
      (static_cast<uint32_t>(static_cast<uint16_t>(max_i)) << 16));
  atomic_store(&io.iq_q_range,
      static_cast<uint16_t>(min_q) |
      (static_cast<uint32_t>(static_cast<uint16_t>(max_q)) << 16));
}

uint32_t stack_free_bytes() {
  const volatile uint32_t *cursor = _susrstack;
  const volatile uint32_t *const end = _eusrstack;
  while (cursor < end && *cursor == kStackCanary)
    ++cursor;
  return static_cast<uint32_t>(
      reinterpret_cast<uintptr_t>(cursor) -
      reinterpret_cast<uintptr_t>(_susrstack));
}

bool select_timer_dividers(uint32_t timer_clock, uint32_t sample_rate,
                           uint16_t *prescaler, uint16_t *period,
                           uint32_t *combined_divider) {
  if (sample_rate == 0)
    return false;
  const uint32_t divider =
      (timer_clock + sample_rate / 2u) / sample_rate;
  for (uint32_t p = 1; p <= 65536u && p <= divider; ++p) {
    if (divider % p == 0 && divider / p <= 65536u) {
      *prescaler = static_cast<uint16_t>(p - 1u);
      *period = static_cast<uint16_t>(divider / p - 1u);
      *combined_divider = divider;
      return true;
    }
  }
  return false;
}

bool init_sample_timer(uint32_t sample_rate) {
  uint16_t prescaler = 0;
  uint16_t period = 0;
  uint32_t divider = 0;
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM3, ENABLE);
  /* TIM3 is clocked from the HB1/HCLK domain on CH32H417. There is no
     RCC_TIMClockSourDivConfig API (or separate TIM3 /2 gate) in this SDK. */
  if (!select_timer_dividers(HCLKClock, sample_rate, &prescaler,
                             &period, &divider) ||
      (HCLKClock + divider / 2u) / divider != sample_rate)
    return false;
  io.latched.adc_timer_clock_hz = HCLKClock;
  io.latched.adc_timer_divisor = divider;

  TIM_DeInit(TIM3);
  TIM_TimeBaseInitTypeDef timer{};
  timer.TIM_Prescaler = prescaler;
  timer.TIM_CounterMode = TIM_CounterMode_Up;
  timer.TIM_Period = period;
  timer.TIM_ClockDivision = TIM_CKD_DIV1;
  timer.TIM_RepetitionCounter = 0;
  TIM_TimeBaseInit(TIM3, &timer);
  TIM_SelectOutputTrigger(TIM3, TIM_TRGOSource_Update);

  /* The V5F cycle CSR is not a wall clock across WFI. Use a free-running HB1 timer to
     measure the ADC cadence across both active and sleeping time. At 100 kHz
     the 16-bit counter wraps after 655 ms; 512 banks take 205 ms at 2 Msps. */
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM2, ENABLE);
  TIM_DeInit(TIM2);
  TIM_TimeBaseInitTypeDef rate_timer{};
  rate_timer.TIM_Prescaler = HCLKClock / kAdcRateTimerHz - 1u;
  rate_timer.TIM_CounterMode = TIM_CounterMode_Up;
  rate_timer.TIM_Period = UINT16_MAX;
  rate_timer.TIM_ClockDivision = TIM_CKD_DIV1;
  TIM_TimeBaseInit(TIM2, &rate_timer);
  return true;
}

bool calibrate_adc(ADC_TypeDef *adc) {
  ADC_Cmd(adc, ENABLE);
  ADC_BufferCmd(adc, DISABLE);
  const uint32_t settle_started = cycle_count();
  while (cycle_count() - settle_started < SystemCoreClock / 10000u) {}
  ADC_ResetCalibration(adc);
  uint32_t started = cycle_count();
  while (ADC_GetResetCalibrationStatus(adc)) {
    if (cycle_count() - started >= kPeripheralTimeoutCycles)
      return false;
  }
  ADC_StartCalibration(adc);
  started = cycle_count();
  while (ADC_GetCalibrationStatus(adc)) {
    if (cycle_count() - started >= kPeripheralTimeoutCycles)
      return false;
  }
  return true;
}

bool init_usbhs_pll() {
  /* USBFS already uses this 480 MHz PLL. Keep its source unchanged once
     enabled, including when USB initialized it from HSI after a warm reset. */
  if ((RCC->CTLR & RCC_USBHS_PLLON) == 0u) {
    RCC_USBHSPLLCLKConfig((RCC->CTLR & RCC_HSERDY)
        ? RCC_USBHSPLLSource_HSE : RCC_USBHSPLLSource_HSI);
    RCC_USBHSPLLReferConfig(RCC_USBHSPLLRefer_25M);
    RCC_USBHSPLLClockSourceDivConfig(RCC_USBHSPLL_IN_Div1);
    RCC_USBHS_PLLCmd(ENABLE);
  }
  const uint32_t started = cycle_count();
  while ((RCC->CTLR & RCC_USBHS_PLLRDY) == 0u) {
    if (cycle_count() - started >= kPeripheralTimeoutCycles)
      return false;
  }
  return true;
}

bool init_rf_adc() {
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_ADC1 | RCC_HB2Periph_GPIOA, ENABLE);
  if (!init_usbhs_pll())
    return false;
  RCC_ADCCLKConfig(RCC_ADCCLKSource_USBHSPLL);
  /* Calibrate at 13.33 MHz, then switch to the SDK's 80 MHz high-speed mode. */
  RCC_ADCUSBHSPLLCLKAsSourceConfig(RCC_USBHS_Div36);

  GPIO_InitTypeDef gpio{};
  gpio.GPIO_Pin = GPIO_Pin_3;
  gpio.GPIO_Mode = GPIO_Mode_AIN;
  GPIO_Init(GPIOA, &gpio);

  ADC_DeInit(ADC1);
  ADC_InitTypeDef adc{};
  adc.ADC_Mode = ADC_Mode_Independent;
  adc.ADC_ScanConvMode = DISABLE;
  adc.ADC_ContinuousConvMode = DISABLE;
  adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_T3_TRGO;
  adc.ADC_DataAlign = ADC_DataAlign_Right;
  adc.ADC_NbrOfChannel = 1;
  adc.ADC_OutputBuffer = ADC_OutputBuffer_Disable;
  adc.ADC_Pga = ADC_Pga_1;
  ADC_Init(ADC1, &adc);
  // RM 11.2.2 requires >=1 us sampling during calibration, before RF starts.
  ADC_RegularChannelConfig(ADC1, ADC_Channel_3, 1,
                           ADC_SampleTime_CyclesMode7);
  ADC_SMP_ModeConfig(ADC1, ADC_Channel_3, ADC_SMP_CFG_MODE0);
  ADC_LowPowerModeCmd(ADC1, DISABLE);
  if (!calibrate_adc(ADC1))
    return false;
  ADC_RegularChannelConfig(ADC1, ADC_Channel_3, 1,
                           ADC_SampleTime_CyclesMode5);
  ADC_SMP_ModeConfig(ADC1, ADC_Channel_3, ADC_SMP_CFG_MODE1);
  RCC_ADCUSBHSPLLCLKAsSourceConfig(RCC_USBHS_Div6);
  ADC_DMACmd(ADC1, ENABLE);
  ADC_ExternalTrigConvCmd(ADC1, ENABLE);
  return true;
}

void init_adc_dma() {
  RCC_HBPeriphClockCmd(RCC_HBPeriph_DMA1, ENABLE);
  DMA_DeInit(DMA1_Channel1);
  DMA_InitTypeDef dma{};
  dma.DMA_PeripheralBaseAddr = reinterpret_cast<uint32_t>(&ADC1->RDATAR);
  dma.DMA_Memory0BaseAddr = reinterpret_cast<uint32_t>(adc_raw[0]);
  dma.DMA_DIR = DMA_DIR_PeripheralSRC;
  dma.DMA_BufferSize = 2u * kAdcSamplesPerBank;
  dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
  dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
  dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
  dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
  dma.DMA_Mode = DMA_Mode_Circular;
  dma.DMA_Priority = DMA_Priority_VeryHigh;
  dma.DMA_M2M = DMA_M2M_Disable;
  dma.DMA_BufferMode = DMA_SingleBufferMode;
  dma.DMA_Memory1BaseAddr = 0;
  dma.DMA_DoubleBuffer_StartMemory = DMA_DoubleBufferMode_Memory_0;
  DMA_Init(DMA1_Channel1, &dma);
  DMA_MuxChannelConfig(DMA_MuxChannel1, 0x78);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL1);
  DMA_ITConfig(DMA1_Channel1, DMA_IT_HT | DMA_IT_TC | DMA_IT_TE, ENABLE);
  // Leave the top PFIC priority to USB EP0/control traffic. The ADC ISR still
  // outranks PCM DMA and remains deterministic, while USB can preempt its DDC
  // work briefly instead of missing the host's setup/address handshake.
  NVIC_SetPriority(DMA1_Channel1_IRQn, 1);
  NVIC_EnableIRQ(DMA1_Channel1_IRQn);
}

void disable_pcm_output(uint32_t reason) {
  io.pcm_disabled = 1;
  __atomic_fetch_or(&io.latched.pcm_output_errors, reason, __ATOMIC_RELAXED);
  pcm_i2s->CTLR2 &= static_cast<uint16_t>(~SPI_I2S_DMAReq_Tx);
  pcm_i2s->I2SCFGR &= static_cast<uint16_t>(~UINT16_C(0x0400));
  DMA1_Channel5->CFGR &= static_cast<uint16_t>(~DMA_CFGR1_EN);
  io.pcm_started = 0;
  io.pcm_restart_pending = 0;
}

void init_pcm_i2s() {
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO, ENABLE);
  GPIO_InitTypeDef gpio{};
  gpio.GPIO_Speed = GPIO_Speed_Very_High;
  gpio.GPIO_Mode = GPIO_Mode_AF_PP;
#if DREAM_CH32_PCM_I2S == 3
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_SPI3, ENABLE);
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOA | RCC_HB2Periph_GPIOB |
                        RCC_HB2Periph_GPIOC, ENABLE);
  GPIO_PinAFConfig(GPIOA, GPIO_PinSource4, GPIO_AF6);  // LRCK
  gpio.GPIO_Pin = GPIO_Pin_4;
  GPIO_Init(GPIOA, &gpio);
  GPIO_PinAFConfig(GPIOC, GPIO_PinSource10, GPIO_AF6); // BCK
  gpio.GPIO_Pin = GPIO_Pin_10;
  GPIO_Init(GPIOC, &gpio);
  GPIO_PinAFConfig(GPIOB, GPIO_PinSource2, GPIO_AF7);  // DAC DIN
  gpio.GPIO_Pin = GPIO_Pin_2;
  GPIO_Init(GPIOB, &gpio);
  SPI_I2S_DeInit(pcm_i2s);
  RCC_I2S3CLKConfig(RCC_I2S3CLKSource_SYSCLK);
#else
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_SPI2, ENABLE);
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOB | RCC_HB2Periph_GPIOC, ENABLE);
  GPIO_PinAFConfig(GPIOB, GPIO_PinSource12, GPIO_AF5);
  gpio.GPIO_Pin = GPIO_Pin_12;
  GPIO_Init(GPIOB, &gpio);
  GPIO_PinAFConfig(GPIOB, GPIO_PinSource13, GPIO_AF5);
  gpio.GPIO_Pin = GPIO_Pin_13;
  GPIO_Init(GPIOB, &gpio);
  GPIO_PinAFConfig(GPIOC, GPIO_PinSource1, GPIO_AF5);
  gpio.GPIO_Pin = GPIO_Pin_1;
  GPIO_Init(GPIOC, &gpio);

  SPI_I2S_DeInit(pcm_i2s);
  RCC_I2S2CLKConfig(RCC_I2S2CLKSource_SYSCLK);
#endif
  I2S_InitTypeDef i2s{};
  i2s.I2S_Mode = I2S_Mode_MasterTx;
  i2s.I2S_Standard = I2S_Standard_Phillips;
  i2s.I2S_DataFormat = I2S_DataFormat_16b;
  i2s.I2S_MCLKOutput = I2S_MCLKOutput_Disable;
  i2s.I2S_AudioFreq = kPcmSampleRate;
  i2s.I2S_CPOL = I2S_CPOL_High;
  I2S_Init(pcm_i2s, &i2s);
  /* WCH's helper rounds to the nearest half-divider. If that result would
     clock audio faster than the native PCM rate, select the next slower divider. This
     turns clock quantization into harmless producer backpressure instead of
     a periodic underrun. */
  uint32_t i2s_divisor =
      2u * (pcm_i2s->I2SPR & UINT16_C(0x00ff)) +
      ((pcm_i2s->I2SPR & UINT16_C(0x0100)) != 0 ? 1u : 0u);
  if (SystemClock > 32u * kPcmSampleRate * i2s_divisor &&
      i2s_divisor < 511u) {
    ++i2s_divisor;
    pcm_i2s->I2SPR = static_cast<uint16_t>(
        (i2s_divisor / 2u) | ((i2s_divisor & 1u) << 8));
  }
  io.latched.pcm_clock_hz = SystemClock;
  io.latched.pcm_i2s_divisor = i2s_divisor;

  DMA_DeInit(DMA1_Channel5);
  DMA_InitTypeDef dma{};
  dma.DMA_PeripheralBaseAddr = reinterpret_cast<uint32_t>(&pcm_i2s->DATAR);
  dma.DMA_Memory0BaseAddr = reinterpret_cast<uint32_t>(pcm_samples);
  dma.DMA_DIR = DMA_DIR_PeripheralDST;
  dma.DMA_BufferSize = kPcmSamples;
  dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
  dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
  dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
  dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
  dma.DMA_Mode = DMA_Mode_Circular;
  dma.DMA_Priority = DMA_Priority_High;
  dma.DMA_M2M = DMA_M2M_Disable;
  dma.DMA_BufferMode = DMA_SingleBufferMode;
  dma.DMA_Memory1BaseAddr = 0;
  dma.DMA_DoubleBuffer_StartMemory = DMA_DoubleBufferMode_Memory_0;
  DMA_Init(DMA1_Channel5, &dma);
  DMA_MuxChannelConfig(DMA_MuxChannel5, kPcmDmaRequest);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL5);
  DMA_ITConfig(DMA1_Channel5, DMA_IT_HT | DMA_IT_TC | DMA_IT_TE, ENABLE);
  NVIC_SetAllocateIRQ(DMA1_Channel5_IRQn, Core_ID_V5F);
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  // ADC DMA owns the tighter deadline. Levels are encoded in bits 7:5.
  NVIC_SetPriority(DMA1_Channel5_IRQn, 1u << 5);
#else
  NVIC_SetPriority(DMA1_Channel5_IRQn, 1);
#endif
  NVIC_EnableIRQ(DMA1_Channel5_IRQn);
}

bool start_pcm() {
  if (io.pcm_disabled)
    return false;
  if (io.pcm_started)
    return true;
  DMA_Cmd(DMA1_Channel5, ENABLE);
  if (!wait_dma_state(DMA1_Channel5, true, SystemCoreClock / 1000u)) {
    disable_pcm_output(DREAM_CH32_IO_FAULT_PCM_DMA);
    return false;
  }
  NVIC_DisableIRQ(DMA1_Channel5_IRQn);
  if (!io.pcm_disabled) {
    SPI_I2S_DMACmd(pcm_i2s, SPI_I2S_DMAReq_Tx, ENABLE);
    io.pcm_last_dma_cycle = 0;
    I2S_Cmd(pcm_i2s, ENABLE);
    io.pcm_started = 1;
  }
  NVIC_EnableIRQ(DMA1_Channel5_IRQn);
  return !io.pcm_disabled;
}

bool restart_pcm_queue() {
  SPI_I2S_DMACmd(pcm_i2s, SPI_I2S_DMAReq_Tx, DISABLE);
  I2S_Cmd(pcm_i2s, DISABLE);
  DMA_Cmd(DMA1_Channel5, DISABLE);
  if (!wait_dma_state(DMA1_Channel5, false, SystemCoreClock / 1000u)) {
    disable_pcm_output(DREAM_CH32_IO_FAULT_PCM_DMA);
    return false;
  }
  DMA1_Channel5->CNTR = kPcmSamples;
  DMA1_Channel5->MADDR = reinterpret_cast<uint32_t>(pcm_samples);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL5);
  atomic_store(&io.pcm_produced, 0);
  atomic_store(&io.pcm_completed, 0);
  io.pcm_fill = 0;
  io.pcm_started = 0;
  io.pcm_restart_pending = 0;
  return true;
}

void copy_pcm(int16_t *destination, const int16_t *source, size_t count) {
  if (((reinterpret_cast<uintptr_t>(destination) |
        reinterpret_cast<uintptr_t>(source) | count) & 3u) == 0) {
    uint32_t *out = reinterpret_cast<uint32_t *>(destination);
    const uint32_t *in = reinterpret_cast<const uint32_t *>(source);
    for (size_t i = 0; i < count / 2; ++i)
      out[i] = in[i];
    return;
  }
  for (size_t i = 0; i < count; ++i)
    destination[i] = source[i];
}

#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
void pump_dac_pcm() {
  // A DMA half is writable after its completion count is published.
  while (!io.pcm_disabled && !io.pcm_restart_pending) {
    const size_t queued = dac_pending.samples;
    const size_t silence = dac_pending.silence_samples;
    if (queued == 0 && silence == 0) return;
    const uint32_t produced = atomic_load(&io.pcm_produced);
    if (produced - atomic_load(&io.pcm_completed) >= 2u) return;

    int16_t *out = &pcm_samples[(produced & 1u) * kPcmSamplesPerHalf + io.pcm_fill];
    const size_t space = kPcmSamplesPerHalf - io.pcm_fill;
    size_t copied;
    if (queued != 0) {
      const size_t pos = dac_pending.read;
      const size_t stride = dac_pending.mono ? 1u : 2u;
      const bool first = pos < kDacPendingFast;
      const int16_t *in = first ? dac_pending_fast + pos
          : dac_pending_tail + (pos - kDacPendingFast);
      const size_t bank = first ? kDacPendingFast - pos
          : kDacPendingFast + kDacPendingTail - pos;
      const size_t available = queued < bank ? queued : bank;
      const size_t take = available < space / 2 * stride
          ? available : space / 2 * stride;
      if (dac_pending.mono) {
        for (size_t i = 0; i < take; ++i)
          out[2 * i] = out[2 * i + 1] = in[i];
      } else {
        copy_pcm(out, in, take);
      }
      dac_pending.read = pos + take == kDacPendingCapacity ? 0 : pos + take;
      dac_pending.samples = queued - take;
      copied = take / stride * 2;
    } else {
      copied = silence < space ? silence : space;
      for (size_t i = 0; i < copied; ++i) out[i] = 0;
      dac_pending.silence_samples = silence - copied;
    }

    io.pcm_fill += copied;
    io.pcm_sample_count += copied;
    if (io.pcm_fill == kPcmSamplesPerHalf) {
      io.pcm_fill = 0;
      if (produced == 1u && !io.pcm_started)
        dac_pending.prime_adc_block = atomic_load(&io.adc_completed);
      atomic_store(&io.pcm_produced, produced + 1u);
      update_max(&io.pcm_max_queued,
                 produced + 1u - atomic_load(&io.pcm_completed));
    }
  }
}

void start_primed_dac(bool producer_blocked = false) {
  if (io.pcm_started || io.pcm_disabled || io.pcm_restart_pending ||
      atomic_load(&io.pcm_produced) - atomic_load(&io.pcm_completed) < 2u)
    return;

  // After filling the two DMA halves, keep up to one 4096-frame xHE AU
  // queued before starting. Release the reserve early if the next AU will
  // not fit, or if the transmitter stops before supplying the next AU.
  constexpr uint32_t reserve_frames = 4096;
  constexpr uint32_t prime_timeout_banks =
      kRfAdcSampleRate / (5u * kAdcSamplesPerBank);  // 200 ms
  const uint32_t elapsed =
      atomic_load(&io.adc_completed) - dac_pending.prime_adc_block;
  if (producer_blocked || !dac_pending.mono ||
      dac_pending.silence_samples != 0 ||
      dac_pending.samples >= reserve_frames || elapsed >= prime_timeout_banks)
    start_pcm();
}

bool queue_dac_pcm(const int16_t *samples, size_t count) {
  if (count == 0) return true;
  bool silence = true, mono = true;
  for (size_t i = 0; (silence || mono) && i < count; i += 2) {
    silence = silence && samples[i] == 0 && samples[i + 1] == 0;
    mono = mono && samples[i] == samples[i + 1];
  }
  const size_t packed = mono ? count / 2 : count;
  NVIC_DisableIRQ(DMA1_Channel5_IRQn);
  __asm__ volatile("" ::: "memory");
  bool accepted = true;
  if (silence) {
    dac_pending.silence_samples = dac_pending.silence_samples + count;
  } else if (packed <= kDacPendingCapacity - dac_pending.samples &&
             dac_pending.silence_samples == 0 &&
             (dac_pending.samples == 0 || dac_pending.mono == mono)) {
    if (dac_pending.samples == 0)
      dac_pending.read = 0;
    size_t write = (dac_pending.read + dac_pending.samples) % kDacPendingCapacity;
    size_t copied = 0;
    while (copied < packed) {
      const bool first = write < kDacPendingFast;
      int16_t *out = first ? dac_pending_fast + write
          : dac_pending_tail + (write - kDacPendingFast);
      const size_t bank = first ? kDacPendingFast - write
                                : kDacPendingCapacity - write;
      const size_t left = packed - copied;
      const size_t take = left < bank ? left : bank;
      if (mono) {
        for (size_t i = 0; i < take; ++i)
          out[i] = samples[2 * (copied + i)];
      } else {
        copy_pcm(out, samples + copied, take);
      }
      write += take;
      if (write == kDacPendingCapacity) write = 0;
      copied += take;
    }
    dac_pending.mono = mono;
    dac_pending.samples = dac_pending.samples + packed;
  } else {
    accepted = false;
  }
  pump_dac_pcm();
  __asm__ volatile("" ::: "memory");
  NVIC_EnableIRQ(DMA1_Channel5_IRQn);
  start_primed_dac();
  return accepted;
}
#endif

}  // namespace

extern "C" void dream_ch32_audio_io_stack_watermark_init(void) {
  uint32_t *cursor = _susrstack;
  const uintptr_t current_sp = stack_pointer();
  const uintptr_t paint_end = current_sp > 128u ? current_sp - 128u : 0u;
  while (reinterpret_cast<uintptr_t>(cursor) + sizeof(*cursor) <= paint_end)
    *cursor++ = kStackCanary;
  io.latched.stack_min_free = stack_free_bytes();
}

extern "C" void dream_ch32_audio_io_watchdog_start(
    uint32_t watchdog_reset_boot) {
  io.latched.watchdog_reset_boot = watchdog_reset_boot != 0 ? 1u : 0u;
  IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
  IWDG_SetPrescaler(IWDG_Prescaler_256);
  IWDG_SetReload(0x0fff);
  IWDG_ReloadCounter();
  IWDG_Enable();
  io.watchdog_started = 1;
}

static volatile int32_t io_init_result;

extern "C" int dream_ch32_audio_io_init(uint32_t iq_sample_rate,
                                          uint32_t rf_tune_hz) {
  int init_rc = 0;
  io_init_result = -1000; /* in progress */
  if (iq_sample_rate != kIqSampleRate) {
    latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
    { init_rc = -1; goto init_done; }
  }
  if (dream_ch32_rf_ddc_init(&io.ddc, rf_tune_hz, 0) != 0) {
    latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
    { init_rc = -2; goto init_done; }
  }
#ifdef DREAM_CH32_WIDE_DRM
  dream_ch32_rf_ddc_set_channel_profile(&io.ddc,
      DREAM_CH32_RF_CHANNEL_FULL_18K_USB);
#endif
  /* The small V3F launcher owns clock setup. Refuse an unexpected tree before
     touching the USBHS PLL, which could itself be a system-clock source in a
     different SDK configuration. */
  if (SystemCoreClock != 400000000u || HCLKClock != 100000000u) {
    latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
    { init_rc = -3; goto init_done; }
  }
#ifdef DREAM_CH32_V3F_DDC
  /* ADC1/TIM3/DMA1_Channel1 belong to the V3F image, which captures
     continuously into the cross-core ring. Verify its control block is live
     and converge both images on this build's tune; a stale or missing V3F
     image is a latched fault plus the watchdog's IQ-progress rule, not a
     silent failure. */
  {
    dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
    if (v3->magic != DREAM_V3_DDC_MAGIC ||
        v3->version != DREAM_V3_DDC_VERSION ||
        v3->adc_sample_rate != kRfAdcSampleRate ||
        v3->input_stride != DREAM_CH32_RF_INPUT_STRIDE ||
#ifdef DREAM_CH32_RF_PREFILTER_8X
        v3->rf_filter_flags != DREAM_V3_DDC_FILTER_ALIAS17 ||
#else
        v3->rf_filter_flags != 0u ||
#endif
        v3->cic_gain_shift != DREAM_CH32_RF_CIC_GAIN_SHIFT ||
        v3->post_gain_shift != DREAM_CH32_RF_POST_GAIN_SHIFT) {
      latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
      { init_rc = -4; goto init_done; }
    }
    v3->request_tune_hz = rf_tune_hz;
    dream_v3_store_release(&v3->request_seq, v3->request_seq + 1u);
    /* No V5F ADC interrupt exists in the split, so the IQ wait needs a
       guaranteed wfi wake at the block cadence. TIM2 belongs to the V5F and
       does nothing but wake the foreground; actual progress is the drained
       ring. TIM2_IRQn > 31 means the V5F allocation always succeeds. */
    RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM2, ENABLE);
    TIM_DeInit(TIM2);
    TIM_TimeBaseInitTypeDef wake{};
    wake.TIM_Prescaler = 999u; /* 100 MHz HCLK -> 100 kHz tick */
    wake.TIM_CounterMode = TIM_CounterMode_Up;
    wake.TIM_Period = 39u; /* 400 us, matching the V3F block cadence */
    wake.TIM_ClockDivision = TIM_CKD_DIV1;
    wake.TIM_RepetitionCounter = 0;
    TIM_TimeBaseInit(TIM2, &wake);
    TIM_ClearITPendingBit(TIM2, TIM_IT_Update);
    TIM_ITConfig(TIM2, TIM_IT_Update, ENABLE);
    NVIC_SetAllocateIRQ(TIM2_IRQn, Core_ID_V5F);
    NVIC_SetPriority(TIM2_IRQn, 3);
    NVIC_EnableIRQ(TIM2_IRQn);
    TIM_Cmd(TIM2, ENABLE);
  }
#else
  if (!init_sample_timer(kRfAdcSampleRate)) {
    latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
    { init_rc = -4; goto init_done; }
  }
  if (!init_rf_adc()) {
    latch_fault(DREAM_CH32_IO_FAULT_CLOCK);
    { init_rc = -5; goto init_done; }
  }
  init_adc_dma();
#endif
#ifdef DREAM_CH32_NO_DAC_OUTPUT
  /* USB PCM is tapped before this intentional output disable. An absent DAC
     needs no I2S clock or DMA queue, and must never pace the receiver. */
  io.pcm_disabled = 1;
#else
  init_pcm_i2s();
#endif
  io.latched.adc_sample_rate_hz = kRfAdcSampleRate;
  io.latched.iq_sample_rate_hz = kIqSampleRate;
  io.latched.rf_tune_hz = rf_tune_hz;
  io.latched.ddc_deadline_cycles =
      static_cast<uint32_t>(static_cast<uint64_t>(SystemCoreClock) *
                            kAdcSamplesPerBank / kRfAdcSampleRate);
  io.initialized = 1;
  init_rc = 0;
init_done:
  io_init_result = init_rc;
  return init_rc;
}

extern "C" void dream_ch32_audio_io_stop(void) {
#ifdef DREAM_CH32_V3F_DDC
  TIM_Cmd(TIM2, DISABLE);
  dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
  if (v3->magic == DREAM_V3_DDC_MAGIC && v3->version == DREAM_V3_DDC_VERSION) {
    v3->command = DREAM_V3_DDC_CMD_STOP;
    dream_v3_store_release(&v3->command_seq, v3->command_seq + 1u);
  }
#else
  TIM_Cmd(TIM2, DISABLE);
  TIM_Cmd(TIM3, DISABLE);
  ADC_ExternalTrigConvCmd(ADC1, DISABLE);
  DMA_Cmd(DMA1_Channel1, DISABLE);
#endif
  if (io.pcm_started) {
    SPI_I2S_DMACmd(pcm_i2s, SPI_I2S_DMAReq_Tx, DISABLE);
    I2S_Cmd(pcm_i2s, DISABLE);
    DMA_Cmd(DMA1_Channel5, DISABLE);
  }
  io.initialized = 0;
  io.rf_started = 0;
  io.pcm_started = 0;
}

extern "C" int dream_ch32_audio_io_recover_iq_overrun(void) {
  /* Any input-path fault that makes iq_source return -2 (ADC/DMA faults, a
     DDC deadline miss, an IQ ring overrun) leaves the receiver idle and the
     watchdog unfed. All of them recover through the same V3F STOP/reset
     handshake; refusing everything but IQ_OVERRUN parks the box in the
     terminal console after a deadline miss. */
  constexpr uint32_t kRecoverableInputFaults =
      DREAM_CH32_IO_FAULT_ADC_DMA | DREAM_CH32_IO_FAULT_ADC_OVERRUN |
      DREAM_CH32_IO_FAULT_DDC_DEADLINE | DREAM_CH32_IO_FAULT_IQ_OVERRUN;
  if (io.initialized ||
      (atomic_load(&io.faults) & kRecoverableInputFaults) == 0)
    return 0;
  size_t dream_failures = 0;
  size_t fdk_failures = 0;
  dream_ch32_allocator_get_usage(nullptr, nullptr, &dream_failures);
  fdk_ch32_allocator_get_usage(nullptr, nullptr, &fdk_failures);
  if (dream_failures || fdk_failures || dream_ch32_allocator_validate() ||
      fdk_ch32_allocator_validate() || stack_free_bytes() < kMinimumStackRunway)
    return 0;
#ifdef DREAM_CH32_V3F_DDC
  /* stop() posted STOP after the decoder released its receiver. The V3F
     acknowledges only after capture, DMA parity, DDC history and its ring
     counters have been reset. Never reset V5F's consumer shadow earlier. */
  dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
  const uint32_t stop_seq = dream_v3_load_acquire(&v3->command_seq);
  const uint32_t wait_started = cycle_count();
  while (dream_v3_load_acquire(&v3->command_ack) != stop_seq) {
    if (cycle_count() - wait_started >= kPeripheralTimeoutCycles)
      return 0;
    dream_ch32_audio_io_service();
  }
  if (v3->faults != 0u || v3->produced_pairs != 0u ||
      v3->consumed_pairs != 0u || v3->completed_blocks != 0u)
    return 0;
#endif

  const uint32_t tune = io.latched.rf_tune_hz;
  const uint32_t channel_profile = io.ddc.channel_profile;
  const uint32_t boot = io.latched.watchdog_reset_boot;
  const uint32_t restarts = io.latched.iq_restarts + 1u;
  const uint32_t first = io.first_fault;
  const uint32_t first_block = io.first_fault_adc_completed;
  const uint32_t overrun_stage = io.latched.iq_overrun_stage;
  uint32_t slow_stage = 0;
  uint32_t slow_cycles = 0;
  for (int stage = 0; stage < DREAM_PROFILE_EXCLUSIVE_STAGE_COUNT; ++stage) {
    if (stage == DREAM_PROFILE_INPUT || stage == DREAM_PROFILE_OUTPUT)
      continue; // Blocking IO wait time is not a receiver compute burst.
    dream_profile_stats stats{};
    dream_profile_get_stats(static_cast<dream_esp32_profile_stage>(stage), &stats);
    if (stats.max_cycles > slow_cycles) {
      slow_stage = static_cast<uint32_t>(stage) + 1u;
      slow_cycles = stats.max_cycles;
    }
  }
  const uint8_t watchdog_started = io.watchdog_started;
#ifdef DREAM_CH32_V3F_DDC
  NVIC_DisableIRQ(TIM2_IRQn);
  NVIC_ClearPendingIRQ(TIM2_IRQn);
#else
  NVIC_DisableIRQ(DMA1_Channel1_IRQn);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL1);
  NVIC_ClearPendingIRQ(DMA1_Channel1_IRQn);
#endif
  NVIC_DisableIRQ(DMA1_Channel5_IRQn);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL5);
  NVIC_ClearPendingIRQ(DMA1_Channel5_IRQn);
  /* Both DMA engines are stopped and the old receiver has been destroyed.
     Reset bank parity, partial PCM, DDC history and profiling baselines
     together. Reusing any of them would splice discontinuous sample streams.
     Preserve first-fault evidence and leave the running watchdog untouched. */
  memset(&io, 0, sizeof(io));
  io.latched.watchdog_reset_boot = boot;
  io.latched.iq_restarts = restarts;
  io.latched.iq_overrun_stage = overrun_stage;
  io.latched.iq_overrun_slow_stage = slow_stage;
  io.latched.iq_overrun_slow_cycles = slow_cycles;
  io.first_fault = first;
  io.first_fault_adc_completed = first_block;
  io.watchdog_started = watchdog_started;
  if (dream_ch32_audio_io_init(kIqSampleRate, tune) != 0)
    return 0;
  dream_ch32_rf_ddc_set_channel_profile(&io.ddc, channel_profile);
  return 1;
}

#ifdef DREAM_CH32_V3F_DDC
void drain_v3_ddc();
#endif

extern "C" int dream_ch32_acquisition_fft_ready(void) {
  if (!io.initialized || !io.rf_started)
    return 1;
  /* Keep at most 512 queued pairs before one acquisition search
     burst. If a previous stage used that runway, first consume more input;
     unlike dropping IQ, deferring an acquisition estimate preserves time. */
  const uint32_t consumed = atomic_load(&io.iq_consumed);
  const uint32_t queued = atomic_load(&io.iq_produced) - consumed;
  if (queued <= 512u)
    return 1;
  ++io.latched.acquisition_fft_deferred;
  return 0;
}

extern "C" int dream_ch32_fec_ready(unsigned channel) {
  dream_ch32_rx_stage = DREAM_PROFILE_ACTIVE_FAC + channel;
  if (!io.initialized || !io.rf_started)
    return 1;
  const uint32_t consumed = atomic_load(&io.iq_consumed);
  const uint32_t queued = atomic_load(&io.iq_produced) - consumed;
  if (queued <= 512u)
    return 1;
  ++io.latched.fec_deferred;
  return 0;
}

#if !DREAM_CH32_RF_USB_INPUT
extern "C" int dream_ch32_msc_refinement_ready(void) {
  const uint32_t consumed = atomic_load(&io.iq_consumed);
  const uint32_t queued = atomic_load(&io.iq_produced) - consumed;
  return !io.initialized || !io.rf_started || queued <= kIqRingPairs / 4u;
}
#endif

extern "C" int dream_ch32_live_usb_pcm_pending(void) __attribute__((weak));
#if defined(DREAM_CH32_ASYNC_USB_AUDIO)
#ifndef DREAM_CH32_NO_DAC_OUTPUT
#error The USB audio queue reuses the disabled DAC buffer
#endif
static_assert(kPcmSamples == 4096, "USB PCM tail size");
extern "C" int16_t *dream_ch32_live_usb_pcm_tail(void) {
  return pcm_samples;
}
#endif

#if defined(DREAM_CH32_ASYNC_DAC_AUDIO) || defined(DREAM_CH32_ASYNC_USB_AUDIO)
extern "C" int dream_ch32_audio_init_ready(void) {
  return !io.initialized || !io.rf_started ||
      atomic_load(&io.iq_produced) - atomic_load(&io.iq_consumed) <= 128u;
}
#endif

#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
extern "C" int dream_ch32_dac_decode_ready(unsigned mono_frames) {
  if (io.pcm_disabled || io.pcm_restart_pending)
    return 1;
  const size_t queued = dac_pending.samples;
  const bool room = dac_pending.silence_samples == 0 &&
      (queued == 0 || (mono_frames != 0 && dac_pending.mono &&
                      mono_frames <= kDacPendingCapacity - queued));
  if (!room)
    start_primed_dac(true);
  return room;
}
#endif

extern "C" int dream_ch32_audio_decode_ready(void) {
  if (dream_ch32_live_usb_pcm_pending && dream_ch32_live_usb_pcm_pending())
    return 0;
  if (!io.initialized || !io.rf_started)
    return 1;
#if defined(DREAM_XHE_CODEC_FFMPEG) && !defined(DREAM_CH32_V3F_DDC) && \
    DREAM_CH32_XHE_PCM_RATE == 48000
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  // The foreground decodes at most one AU before returning to the RF graph.
  // Reserve 80 ms of IQ for that burst and the following symbol's RF work.
  // The old fractional limit deferred audio even during normal FEC backlog,
  // letting the compressed FIFO overflow while the DAC starved.
  constexpr uint32_t reserve_pairs = kIqSampleRate * 80u / 1000u;
  static_assert(reserve_pairs < kIqRingPairs, "DAC decode requires IQ runway");
  constexpr uint32_t max_queued = kIqRingPairs - reserve_pairs;
#else
  constexpr uint32_t max_queued = kIqRingPairs / 4u;
#endif
#else
  constexpr uint32_t max_queued = 512u;
#endif
  uint32_t cross_core_pending = 0;
#ifdef DREAM_CH32_V3F_DDC
  /* Read this before the V5F queue: an intervening drain then makes the
     estimate conservative, rather than hiding samples moved between rings. */
  const dream_v3_ddc_control *v3 = DREAM_V3_DDC_CTRL_C;
  cross_core_pending = dream_v3_load_acquire(&v3->produced_pairs) -
                       dream_v3_load_acquire(&v3->consumed_pairs);
  if (cross_core_pending > max_queued)
    return 0;
#endif
  const uint32_t queued = atomic_load(&io.iq_produced) -
                          atomic_load(&io.iq_consumed);
  /* The scheduler runs one AU per process cycle, then returns to IQ. */
  return queued <= max_queued - cross_core_pending;
}

extern "C" void dream_ch32_audio_burst_probe(unsigned phase) {
  static uint32_t started, adc_start, queued_start, cross_start, irq_start,
                  status_start, init;
#ifdef DREAM_CH32_V3F_DDC
  const dream_v3_ddc_control *v3 = DREAM_V3_DDC_CTRL_C;
  const uint32_t adc = dream_v3_load_acquire(&v3->completed_blocks);
  const uint32_t cross = dream_v3_load_acquire(&v3->produced_pairs) -
                         dream_v3_load_acquire(&v3->consumed_pairs);
  const uint32_t irq = io.v3_drain_calls;
#else
  const uint32_t adc = io.adc_completed, cross = 0, irq = 0;
#endif
  const uint32_t queued = atomic_load(&io.iq_produced) - atomic_load(&io.iq_consumed);
  if (phase != 0u) {
    started = cycle_count();
    adc_start = adc;
    queued_start = queued;
    cross_start = cross;
    irq_start = irq;
    status_start = 0;
    init = phase;
  } else {
    const uint32_t elapsed = cycle_count() - started;
    if (elapsed <= dream_ch32_audio_burst_debug[0]) return;
    const uint32_t record[] = {elapsed, adc - adc_start, queued_start,
        cross_start, queued, cross, status_start, 0,
        irq_start, irq, init, io.faults};
    memcpy(dream_ch32_audio_burst_debug, record, sizeof(record));
  }
}

extern "C" int dream_ch32_audio_io_iq_source(int16_t *samples,
                                               size_t sample_count,
                                               void *) {
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  start_primed_dac();
#endif
  if (samples == nullptr || (sample_count & 1u) != 0 || !io.initialized)
    return -1;
  if (atomic_load(&io.faults) &
      (DREAM_CH32_IO_FAULT_ADC_DMA | DREAM_CH32_IO_FAULT_ADC_OVERRUN |
       DREAM_CH32_IO_FAULT_DDC_DEADLINE |
       DREAM_CH32_IO_FAULT_IQ_OVERRUN))
    return -2;
  if (!start_rf_capture())
    return -2;
  const uint32_t started = cycle_count();
  bool waited = false;
  size_t pairs_left = sample_count / 2u;
  while (pairs_left != 0) {
    dream_ch32_audio_io_service();
    while (atomic_load(&io.iq_produced) == atomic_load(&io.iq_consumed)) {
      if (atomic_load(&io.faults) &
          (DREAM_CH32_IO_FAULT_ADC_DMA |
           DREAM_CH32_IO_FAULT_ADC_OVERRUN |
           DREAM_CH32_IO_FAULT_DDC_DEADLINE |
           DREAM_CH32_IO_FAULT_IQ_OVERRUN))
        return -2;
      waited = true;
      wait_for_interrupt(DREAM_PROFILE_RF_INPUT_WAIT);
      // DMA wakes this foreground wait even when no DRM frames are syncing;
      // use that cadence to service the CDC endpoint outside interrupt context.
      dream_ch32_audio_io_service();
    }

    const uint32_t consumed = atomic_load(&io.iq_consumed);
    const uint32_t produced = atomic_load(&io.iq_produced);
    size_t available = produced - consumed;
    size_t contiguous = 0;
    const uint32_t *source = iq_span(consumed, &contiguous);
    if (available > contiguous)
      available = contiguous;
    const size_t count = pairs_left < available ? pairs_left : available;
    if ((reinterpret_cast<uintptr_t>(samples) & 3u) == 0) {
      uint32_t *destination = reinterpret_cast<uint32_t *>(samples);
      for (size_t i = 0; i < count; ++i)
        destination[i] = source[i];
    } else {
      for (size_t i = 0; i < count; ++i) {
        const uint32_t value = source[i];
        samples[2 * i] = static_cast<int16_t>(value);
        samples[2 * i + 1] = static_cast<int16_t>(value >> 16);
      }
    }
    samples += 2 * count;
    pairs_left -= count;
    atomic_store(&io.iq_consumed, consumed + count);
  }
  if (waited) {
    ++io.iq_waits;
    update_max(&io.max_iq_wait_cycles, cycle_count() - started);
  }
  return 0;
}

extern "C" void dream_ch32_live_usb_audio(const int16_t *, size_t,
    uint32_t, uint32_t) __attribute__((weak));

extern "C" int dream_ch32_audio_io_usb_audio_ready(void) {
  return !io.faults && atomic_load(&io.iq_produced) -
      atomic_load(&io.iq_consumed) < 3u * kIqRingPairs / 4u;
}
extern "C" uint32_t dream_ch32_audio_io_pcm_sample_rate(void) {
  return kPcmSampleRate;
}

extern "C" int dream_ch32_audio_io_pcm_sink(const int16_t *samples,
                                              size_t sample_count,
                                              uint32_t sample_rate,
                                              uint32_t channels, void *) {
#ifndef DREAM_CH32_NO_USB_AUDIO
  /* Tap before the DAC sink can reject, drop, or disable output. */
  if (dream_ch32_live_usb_audio != nullptr)
    dream_ch32_live_usb_audio(samples, sample_count, sample_rate, channels);
#endif
  if ((sample_count != 0 && samples == nullptr) || sample_rate != kPcmSampleRate ||
      channels != 2u || (sample_count & 1u) != 0 || !io.initialized) {
    disable_pcm_output(DREAM_CH32_IO_FAULT_PCM_FORMAT);
    io.latched.pcm_dropped_samples += static_cast<uint32_t>(sample_count);
    return 0;
  }
  if (io.pcm_disabled) {
    io.latched.pcm_dropped_samples += static_cast<uint32_t>(sample_count);
    return 0;
  }
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  if ((io.pcm_restart_pending && !restart_pcm_queue()) ||
      !queue_dac_pcm(samples, sample_count))
    io.latched.pcm_dropped_samples += static_cast<uint32_t>(sample_count);
#else
  const uint32_t started = cycle_count();
  bool waited = false;
  size_t left = sample_count;
  while (left != 0) {
    if (io.pcm_disabled || (io.pcm_restart_pending && !restart_pcm_queue())) {
      io.latched.pcm_dropped_samples += static_cast<uint32_t>(left);
      return 0;
    }
    const uint32_t wait_started = cycle_count();
    while (atomic_load(&io.pcm_produced) -
               atomic_load(&io.pcm_completed) >=
           2u) {
#ifdef DREAM_XHE_CODEC_FFMPEG
      /* Borrow the H743's emergency RF reserve: the synchronous PCM sink
         must return before its own receiver's IQ queue becomes full. */
      if (atomic_load(&io.iq_produced) - atomic_load(&io.iq_consumed) >=
          3u * kIqRingPairs / 4u) {
        io.latched.pcm_dropped_samples += static_cast<uint32_t>(left);
        return 0;
      }
#endif
      if (io.pcm_disabled || cycle_count() - wait_started > SystemCoreClock / 20u) {
        if (!io.pcm_disabled) disable_pcm_output(DREAM_CH32_IO_FAULT_PCM_DMA);
        io.latched.pcm_dropped_samples += static_cast<uint32_t>(left);
        return 0;
      }
      if (io.pcm_restart_pending) {
        if (!restart_pcm_queue()) {
          io.latched.pcm_dropped_samples += static_cast<uint32_t>(left);
          return 0;
        }
        break;
      }
      waited = true;
      wait_for_interrupt(DREAM_PROFILE_PCM_WAIT);
      dream_ch32_audio_io_service();
    }
    const uint32_t produced = atomic_load(&io.pcm_produced);
    const size_t available = kPcmSamplesPerHalf - io.pcm_fill;
    const size_t count = left < available ? left : available;
    int16_t *destination =
        &pcm_samples[(produced & 1u) * kPcmSamplesPerHalf + io.pcm_fill];
    copy_pcm(destination, samples, count);
    samples += count;
    left -= count;
    io.pcm_fill += count;
    io.pcm_sample_count += count;
    if (io.pcm_fill == kPcmSamplesPerHalf) {
      io.pcm_fill = 0;
      atomic_store(&io.pcm_produced, produced + 1u);
      const uint32_t queued = produced + 1u - atomic_load(&io.pcm_completed);
      update_max(&io.pcm_max_queued, queued);
      if (!io.pcm_started && produced + 1u >= 2u && !start_pcm()) {
        io.latched.pcm_dropped_samples += static_cast<uint32_t>(left);
        return 0;
      }
    }
  }
  if (waited) {
    ++io.pcm_waits;
    update_max(&io.max_pcm_wait_cycles, cycle_count() - started);
  }
#endif
  return 0;
}

extern "C" void dream_ch32_audio_io_status_sink(
    const dream_esp32_status *status, void *) {
  if (status == nullptr)
    return;
  size_t dream_current = 0;
  size_t dream_peak = 0;
  size_t dream_failures = 0;
  size_t fdk_current = 0;
  size_t fdk_peak = 0;
  size_t fdk_failures = 0;
  dream_ch32_allocator_get_usage(&dream_current, &dream_peak,
                                 &dream_failures);
  fdk_ch32_allocator_get_usage(&fdk_current, &fdk_peak, &fdk_failures);
  io.latched.sequence = status->sequence;
  io.latched.dream_heap_current = dream_current;
  io.latched.dream_heap_peak = dream_peak;
  io.latched.dream_heap_failures = dream_failures;
  /* Walking the free list on every status publication would steal memory
     bandwidth from demodulation. Sample fragmentation health on the first
     publication and then every 16th publication (256 receiver process calls).
     current/live growth identifies retention; stable current with a shrinking
     largest extent identifies fragmentation. */
  if (!io.health_initialized || (status->sequence & 15u) == 1u) {
    io.health_initialized = 1;
    io.latched.dream_heap_integrity = dream_ch32_allocator_validate();
    io.latched.fdk_heap_integrity = fdk_ch32_allocator_validate();
    if (io.latched.dream_heap_integrity == 0) {
      dream_ch32_allocator_stats health{};
      dream_ch32_allocator_get_stats(&health);
      io.latched.dream_heap_last_failed_request = health.last_failed_request;
      io.latched.dream_heap_largest_failed_request = health.largest_failed_request;
      io.latched.dream_heap_last_failed_caller = health.last_failed_caller;
      io.latched.dream_heap_largest_free =
          static_cast<uint32_t>(health.primary_largest_free_block);
      io.latched.dream_heap_live_blocks = static_cast<uint32_t>(
          health.allocation_count - health.free_count);
    }
    if (io.latched.dream_heap_integrity != 0 ||
        io.latched.fdk_heap_integrity != 0) {
      if (io.latched.first_dream_heap_integrity == 0 &&
          io.latched.first_fdk_heap_integrity == 0) {
        io.latched.first_dream_heap_integrity =
            io.latched.dream_heap_integrity;
        io.latched.first_fdk_heap_integrity = io.latched.fdk_heap_integrity;
        io.latched.first_heap_fault_sequence = status->sequence;
      }
      latch_fault(DREAM_CH32_IO_FAULT_HEAP_CORRUPTION);
    }
  }
  io.latched.fdk_heap_current = fdk_current;
  io.latched.fdk_heap_peak = fdk_peak;
  io.latched.fdk_heap_failures = fdk_failures;
  const uint32_t stack_free = stack_free_bytes();
  if (io.latched.stack_min_free == 0 ||
      stack_free < io.latched.stack_min_free)
    io.latched.stack_min_free = stack_free;
  if (stack_free < kMinimumStackRunway)
    latch_fault(DREAM_CH32_IO_FAULT_STACK_LOW);
  io.latched.snr_db = status->snr_db;
  io.latched.mer_db = status->mer_db;
  io.latched.wmer_msc_db = status->wmer_msc_db;
  io.latched.wmer_fac_db = status->wmer_fac_db;
  io.latched.audio_superframes = status->audio_superframes;
  io.latched.audio_good_superframes = status->audio_good_superframes;
  io.latched.audio_access_units = status->audio_access_units;
  io.latched.audio_correct_access_units = status->audio_correct_access_units;
  io.latched.audio_produced_samples = status->audio_produced_samples;
  io.latched.audio_last_decoder_error = status->audio_last_decoder_error;
  io.latched.msc_pipeline.deinterleaver_blocks =
      status->msc_deinterleaver_blocks;
  io.latched.msc_pipeline.deinterleaver_cells =
      status->msc_deinterleaver_cells;
  io.latched.msc_pipeline.deinterleaver_resets =
      status->msc_deinterleaver_resets;
  io.latched.msc_pipeline.deinterleaver_pending_cells =
      status->msc_deinterleaver_pending_cells;
  io.latched.msc_pipeline.stream_frame_cells = status->msc_stream_frame_cells;
  io.latched.msc_pipeline.reset_push = status->msc_reset_push;
  io.latched.msc_pipeline.reset_symbol_id = status->msc_reset_symbol_id;
  io.latched.msc_pipeline.reset_frame_id = status->msc_reset_frame_id;
  io.latched.msc_pipeline.reset_cell_count = status->msc_reset_cell_count;
  io.latched.msc_pipeline.mlc_blocks = status->msc_mlc_blocks;
  io.latched.msc_pipeline.demux_blocks = status->msc_demux_blocks;
  io.latched.msc_pipeline.audio_buffer_bits = status->msc_audio_buffer_bits;
  io.latched.msc_pipeline.audio_required_bits = status->msc_audio_required_bits;
  io.latched.msc_pipeline.payload_enabled = status->msc_payload_enabled;
  io.latched.msc_pipeline.acquisition_overlay_active =
      status->acquisition_overlay_active;
  io.latched.acquisition = status->acquisition;
  io.latched.frame_sync = status->frame_sync;
  io.latched.fac = status->fac;
  io.latched.sdc = status->sdc;
  io.latched.msc = status->msc;
  io.latched.selected_audio_service = status->selected_audio_service;

  if (io.watchdog_started && atomic_load(&io.faults) == 0 &&
      dream_failures == 0 && fdk_failures == 0) {
    IWDG_ReloadCounter();
    ++io.latched.watchdog_feeds;
  }

  dream_ch32_audio_io_telemetry snapshot{};
  dream_ch32_audio_io_get_telemetry(&snapshot);
  dream_ch32_audio_io_publish(&snapshot);
}

extern "C" void dream_ch32_audio_io_set_decoder_result(int result) {
  io.latched.decoder_result = result;
}

extern "C" int dream_ch32_audio_io_set_rf_channel_profile(uint32_t profile) {
  if (profile > DREAM_CH32_RF_CHANNEL_FULL_18K_USB)
    return -1;
  /* Preserve the caller's MIE state while excluding the ADC DMA ISR from the
     512-byte FIR-history reset. This is comfortably shorter than one DMA-bank
     interval and makes the shared API deterministic on the eventual V5F. */
  const uint32_t machine_status = __get_MSTATUS();
  __disable_irq();
  const int result = dream_ch32_rf_ddc_set_channel_profile(&io.ddc, profile);
  __set_MSTATUS(machine_status);
  return result;
}

extern "C" uint32_t dream_ch32_audio_io_adc_bank_samples(void) {
  return kAdcSamplesPerBank;
}

extern "C" void dream_ch32_audio_io_get_telemetry(
    dream_ch32_audio_io_telemetry *telemetry) {
  if (telemetry == nullptr)
    return;
  *telemetry = io.latched;
  telemetry->pcm_output_disabled = io.pcm_disabled;
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
  telemetry->pcm_queued_samples =
      dac_pending.samples * (dac_pending.mono ? 2u : 1u) +
      dac_pending.silence_samples;
#endif
#ifdef DREAM_CH32_V3F_DDC
  {
    dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
    if (v3->magic == DREAM_V3_DDC_MAGIC &&
        v3->version == DREAM_V3_DDC_VERSION) {
      telemetry->v3_command_ack = v3->command_ack;
      telemetry->v3_applied_seq = v3->applied_seq;
      telemetry->v3_blocks = v3->completed_blocks;
      telemetry->v3_faults = v3->faults;
      telemetry->v3_polls = v3->reserved[0];
      telemetry->v3_stage = v3->reserved[1];
    }
  }
#endif
  telemetry->io_init_result = io_init_result;
  telemetry->io_initialized = io.initialized;
  telemetry->io_rf_started = io.rf_started;
  telemetry->fault_flags = atomic_load(&io.faults);
  telemetry->first_fault = atomic_load(&io.first_fault);
  telemetry->first_fault_adc_block =
      atomic_load(&io.first_fault_adc_completed);
  telemetry->adc_completed_blocks = atomic_load(&io.adc_completed);
  telemetry->adc_overruns = atomic_load(&io.adc_overruns);
  telemetry->adc_raw_samples = atomic_load(&io.adc_raw_samples);
  telemetry->adc_dma_detail = atomic_load(&io.adc_dma_detail);
#ifdef DREAM_CH32_V3F_DDC
  dream_v3_ddc_control *const v3_health = DREAM_V3_DDC_CTRL_C;
  const uint32_t interval = dream_v3_load_acquire(&v3_health->block_interval_cycles);
  telemetry->adc_measured_rate_hz = interval != 0u
      ? static_cast<uint32_t>((static_cast<uint64_t>(kAdcSamplesPerBank) *
                               HCLKClock) / interval) : 0u;
  const uint32_t adc_range = dream_v3_load_acquire(&v3_health->adc_range);
  const uint32_t adc_bias = dream_v3_load_acquire(&v3_health->adc_bias);
#else
  const uint32_t adc_window_ticks = atomic_load(&io.adc_window_ticks);
  const uint32_t adc_first_block_ticks = atomic_load(&io.adc_first_block_ticks);
  telemetry->adc_measured_rate_hz = adc_window_ticks != 0u
      ? static_cast<uint32_t>((static_cast<uint64_t>(kAdcRateWindowBlocks) *
                              kAdcSamplesPerBank * kAdcRateTimerHz) /
                             adc_window_ticks)
      : adc_first_block_ticks != 0u
          ? static_cast<uint32_t>((static_cast<uint64_t>(kAdcSamplesPerBank) *
                                   kAdcRateTimerHz) / adc_first_block_ticks)
          : 0u;
  const uint32_t adc_range = atomic_load(&io.adc_range);
  const uint32_t adc_bias = atomic_load(&io.adc_bias);
#endif
  telemetry->adc_min_code = static_cast<uint16_t>(adc_range);
  telemetry->adc_max_code = static_cast<uint16_t>(adc_range >> 16);
  telemetry->adc_mean_code = static_cast<uint16_t>(adc_bias);
  telemetry->adc_near_rail_samples =
      static_cast<uint16_t>(adc_bias >> 16);
  const uint32_t iq_i_range = atomic_load(&io.iq_i_range);
  const uint32_t iq_q_range = atomic_load(&io.iq_q_range);
  telemetry->iq_min_i = static_cast<int16_t>(iq_i_range);
  telemetry->iq_max_i = static_cast<int16_t>(iq_i_range >> 16);
  telemetry->iq_min_q = static_cast<int16_t>(iq_q_range);
  telemetry->iq_max_q = static_cast<int16_t>(iq_q_range >> 16);
  telemetry->ddc_output_pairs = atomic_load(&io.ddc_output_pairs);
  telemetry->ddc_dropped_pairs = atomic_load(&io.ddc_dropped_pairs);
  telemetry->ddc_deadline_misses = atomic_load(&io.ddc_deadline_misses);
  telemetry->ddc_max_block_cycles = atomic_load(&io.ddc_max_block_cycles);
  uint32_t cycle_hi_before;
  uint32_t cycle_hi_after;
  do {
    cycle_hi_before = atomic_load(&io.ddc_total_cycles_hi);
    telemetry->ddc_total_cycles_lo = atomic_load(&io.ddc_total_cycles_lo);
    cycle_hi_after = atomic_load(&io.ddc_total_cycles_hi);
  } while (cycle_hi_before != cycle_hi_after);
  telemetry->ddc_total_cycles_hi = cycle_hi_after;
  telemetry->ddc_cic_clip_samples = atomic_load(&io.ddc.cic_clip_samples);
  telemetry->ddc_resampler_clip_samples =
      atomic_load(&io.ddc.resampler_clip_samples);
  telemetry->ddc_output_clip_samples =
      atomic_load(&io.ddc.output_clip_samples);
  telemetry->iq_waits = atomic_load(&io.iq_waits);
  telemetry->iq_max_queued_pairs = atomic_load(&io.iq_max_queued);
  telemetry->iq_consumed_pairs = atomic_load(&io.iq_consumed);
  telemetry->pcm_submitted_blocks = atomic_load(&io.pcm_produced);
  telemetry->pcm_completed_blocks = atomic_load(&io.pcm_completed);
  telemetry->pcm_underruns = atomic_load(&io.pcm_underruns);
  telemetry->pcm_waits = atomic_load(&io.pcm_waits);
  telemetry->pcm_max_queued_blocks = atomic_load(&io.pcm_max_queued);
  telemetry->pcm_samples = atomic_load(&io.pcm_sample_count);
  telemetry->max_iq_wait_cycles = atomic_load(&io.max_iq_wait_cycles);
  telemetry->max_pcm_wait_cycles = atomic_load(&io.max_pcm_wait_cycles);
  telemetry->rf_channel_profile = io.ddc.channel_profile;

  /* Port the H743's interval-based CPU accounting to V5F's cycle profiler.
     This function is only called in foreground (status/console paths), so
     the RISC-V profile counters cannot be torn by a second execution core. */
  uint64_t active_cycles = 0;
  for (int stage = 0; stage < DREAM_PROFILE_EXCLUSIVE_STAGE_COUNT; ++stage) {
    dream_profile_stats stats{};
    dream_profile_get_stats(static_cast<dream_esp32_profile_stage>(stage),
                            &stats);
    active_cycles += stats.cycles;
  }
  const uint32_t adc_completed = atomic_load(&io.adc_completed);
  const uint32_t elapsed_blocks = adc_completed - io.cpu_last_adc_completed;
  uint32_t busy_permille = io.latched.cpu_busy_permille;
  if (elapsed_blocks != 0u && active_cycles >= io.cpu_last_active_cycles) {
    const uint64_t elapsed_cycles = active_cycles - io.cpu_last_active_cycles;
    const uint64_t cycle_budget =
        static_cast<uint64_t>(elapsed_blocks) * kAdcSamplesPerBank *
        SystemCoreClock / kRfAdcSampleRate;
    if (cycle_budget != 0u) {
      uint64_t measured = elapsed_cycles * 1000u / cycle_budget;
      if (measured > 1000u) measured = 1000u;
      busy_permille = static_cast<uint32_t>(measured);
    }
  } else if (active_cycles < io.cpu_last_active_cycles) {
    /* A profiler reset starts a fresh accounting epoch. */
    busy_permille = 0u;
  }
  io.cpu_last_active_cycles = active_cycles;
  io.cpu_last_adc_completed = adc_completed;
  io.latched.cpu_busy_permille = busy_permille;
  io.latched.cpu_headroom_permille = 1000u - busy_permille;

  dream_profile_stats codec{};
  dream_profile_get_stats(DREAM_PROFILE_XHE_CODEC, &codec);
  io.latched.xhe_decode_calls = codec.calls;
  io.latched.xhe_decode_average_cycles = codec.calls != 0u
      ? static_cast<uint32_t>(codec.cycles / codec.calls) : 0u;
  io.latched.xhe_decode_max_cycles = codec.max_cycles;
  telemetry->cpu_busy_permille = io.latched.cpu_busy_permille;
  telemetry->cpu_headroom_permille = io.latched.cpu_headroom_permille;
  telemetry->xhe_decode_calls = io.latched.xhe_decode_calls;
  telemetry->xhe_decode_average_cycles =
      io.latched.xhe_decode_average_cycles;
  telemetry->xhe_decode_max_cycles = io.latched.xhe_decode_max_cycles;
}

extern "C" __attribute__((weak)) void dream_ch32_audio_io_publish(
    const dream_ch32_audio_io_telemetry *) {}

extern "C" __attribute__((weak)) void dream_ch32_audio_io_service(void) {}

extern "C" void dream_ch32_profile_external_irq(void) {
  mark_v5f_wakeup();
}

extern "C" void DMA1_Channel1_IRQHandler(void)
    __attribute__((interrupt("machine")));
extern "C" void DMA1_Channel1_IRQHandler(void) {
  mark_v5f_wakeup();
#ifdef DREAM_CH32_V3F_DDC
  /* The V3F owns this interrupt (NVIC_SetAllocateIRQ in the V3F image); this
     handler must never run. Reaching it means the allocation changed behind
     our back, so stop demodulating rather than corrupting the stream. */
  DMA1->INTFCR = DMA1->INTFR & (DMA1_IT_TE1 | DMA1_IT_TC1);
  latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
  stop_rf_capture_from_isr();
  return;
#else
  const uint32_t pending = DMA1->INTFR &
      (DMA1_IT_TE1 | DMA1_IT_HT1 | DMA1_IT_TC1);
  /* Clearing GL1 clears every channel-1 cause, including the aggregate flag.
     The SDK's DMA_ClearITPendingBit writes this same bit to INTFCR. */
  DMA1->INTFCR = DMA1_IT_GL1;
  if (!io.rf_started)
    return; /* a late IRQ after a fault cannot publish stale data */
  if (pending & DMA1_IT_TE1) {
    latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
    stop_rf_capture_from_isr();
    return; /* never demodulate a bank implicated in a DMA error */
  }
  if (pending & (DMA1_IT_HT1 | DMA1_IT_TC1)) {
    const uint32_t started = cycle_count();
    const uint32_t completed = atomic_load(&io.adc_completed);
    const unsigned events =
        ((pending & DMA1_IT_HT1) ? static_cast<unsigned>(DREAM_ADC_DMA_HALF) : 0u) |
        ((pending & DMA1_IT_TC1) ? static_cast<unsigned>(DREAM_ADC_DMA_FULL) : 0u);
    const uint32_t entry_remaining = DMA1_Channel1->CNTR;
    const int bank = dream_ch32_adc_completed_bank(
        events, entry_remaining, kAdcSamplesPerBank);
    if (bank < 0) {
      io.adc_dma_detail = (1u << 28) | ((events & 3u) << 24) |
                          ((pending & 0xffu) << 16) |
                          (entry_remaining & 0xffffu);
      ++io.adc_overruns;
      latch_fault(DREAM_CH32_IO_FAULT_ADC_OVERRUN);
      stop_rf_capture_from_isr();
      return;
    }
    if ((completed & (kAdcRateWindowBlocks - 1u)) == 0u) {
      const uint16_t now = TIM2->CNT;
      if (completed == 0u)
        atomic_store(&io.adc_first_block_ticks, now);
      else
        atomic_store(&io.adc_window_ticks,
                     static_cast<uint16_t>(now - io.adc_window_start_tick));
      io.adc_window_start_tick = now;
    }
    const uint32_t write = atomic_load(&io.iq_produced);
    const uint32_t read = atomic_load(&io.iq_consumed);
    alignas(4) int16_t converted[
        2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
    size_t contiguous = 0;
    uint32_t *const direct = iq_span(write, &contiguous);
    const size_t free_pairs = kIqRingPairs - (write - read);
    int16_t *const output =
        contiguous >= DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK &&
                free_pairs >= DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK
            ? reinterpret_cast<int16_t *>(direct)
            : converted;

    /* With normal runway the DDC writes each I/Q pair directly into its final
       ring slot. Only a ring-boundary crossing or near-full queue uses the
       small copy buffer, preserving the exact overrun decision below. */
    const size_t pairs = dream_ch32_rf_ddc_process(
        &io.ddc, adc_raw[bank], kAdcSamplesPerBank, output,
        DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    /* The first DDC call warms its instruction path. Keep its full bank
       interval for DDC; health sampling can start on the next bank. */
    if (completed != 0u && (completed & 255U) == 0U) {
#if DREAM_CH32_RF_USB_INPUT
      sample_adc_health(adc_raw[bank], kAdcSamplesPerBank);
#else
      // Bound optional diagnostics inside the centered RF DMA deadline.
      // A contiguous window avoids sampling only one phase of the carrier.
      constexpr size_t kHealthSamples = 128;
      static_assert(kHealthSamples <= kAdcSamplesPerBank, "ADC health window");
      sample_adc_health(adc_raw[bank] + (kAdcSamplesPerBank - kHealthSamples) / 2,
                        kHealthSamples);
#endif
      if (pairs <= DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK)
        sample_iq_health(output, pairs);
    }
    /* Recheck before publishing: USB can preempt the DDC, and measuring only
       its own execution time does not prove this bank stayed inactive. */
    const uint32_t end_remaining = DMA1_Channel1->CNTR;
    const uint32_t end_flags = DMA1->INTFR &
        (DMA1_IT_HT1 | DMA1_IT_TC1);
    if (!dream_ch32_adc_bank_readable(bank, end_remaining,
                                     kAdcSamplesPerBank) || end_flags) {
      /* Keep the failed bank's processing cost visible in ddc=max_cycles;
         otherwise an overrun on the first bank reports zero and hides the
         amount by which the ISR exceeded its DMA ownership window. */
      update_max(&io.ddc_max_block_cycles, cycle_count() - started);
      io.adc_dma_detail = (2u << 28) |
                          ((static_cast<uint32_t>(bank) + 1u) << 24) |
                          ((end_flags & 0xffu) << 16) |
                          (end_remaining & 0xffffu);
      ++io.adc_overruns;
      latch_fault(DREAM_CH32_IO_FAULT_ADC_OVERRUN);
      stop_rf_capture_from_isr();
      return;
    }
    if (cycle_count() - started > io.latched.ddc_deadline_cycles) {
      ++io.ddc_deadline_misses;
      update_max(&io.ddc_max_block_cycles, cycle_count() - started);
      latch_fault(DREAM_CH32_IO_FAULT_DDC_DEADLINE);
      stop_rf_capture_from_isr();
      return;
    }
    if (pairs > DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK ||
        write - read + pairs > kIqRingPairs) {
      io.ddc_dropped_pairs += pairs;
      ++io.adc_overruns;
      latch_fault(DREAM_CH32_IO_FAULT_IQ_OVERRUN);
      stop_rf_capture_from_isr();
    } else {
      if (output == converted) {
        const uint32_t *packed =
            reinterpret_cast<const uint32_t *>(converted);
        for (size_t i = 0; i < pairs; ++i) {
          size_t span = 0;
          *iq_span(write + i, &span) = packed[i];
        }
      }
      atomic_store(&io.iq_produced, write + pairs);
      io.ddc_output_pairs += pairs;
      update_max(&io.iq_max_queued, write + pairs - read);
    }
    io.adc_raw_samples += kAdcSamplesPerBank;
    atomic_store(&io.adc_completed, completed + 1u);
    const uint32_t cycles = cycle_count() - started;
    update_max(&io.ddc_max_block_cycles, cycles);
    const uint32_t previous_total = io.ddc_total_cycles_lo;
    io.ddc_total_cycles_lo = previous_total + cycles;
    if (io.ddc_total_cycles_lo < previous_total)
      ++io.ddc_total_cycles_hi;
    if (cycles > io.latched.ddc_deadline_cycles) {
      ++io.ddc_deadline_misses;
      latch_fault(DREAM_CH32_IO_FAULT_DDC_DEADLINE);
      stop_rf_capture_from_isr();
    }
  }
#endif
}

extern "C" void TIM2_IRQHandler(void) __attribute__((interrupt("machine")));
extern "C" void TIM2_IRQHandler(void) {
  mark_v5f_wakeup();
  /* Feed the larger V5F IQ queue while foreground demodulation is busy.
     This ISR is the sole V5F consumer of the cross-core ring. */
  TIM2->INTFR = (uint16_t)~TIM_IT_Update;
#ifdef DREAM_CH32_V3F_DDC
  drain_v3_ddc();
#endif
}

#ifdef DREAM_CH32_V3F_DDC
/* Consume completed front-end blocks from the cross-core ring and run the
   48 ksps channel FIR into the V5F I/Q ring. Called only by TIM2, even when
   foreground demodulation is busy; never drain from foreground too. The
   V3F ISR is the sole producer, TIM2 is the sole consumer.
   Output ordering and ring math follow the monolithic ISR exactly. */
void drain_v3_ddc() {
  ++io.v3_drain_calls;
  dream_v3_ddc_control *const v3 = DREAM_V3_DDC_CTRL_C;
  if (v3->magic != DREAM_V3_DDC_MAGIC || v3->version != DREAM_V3_DDC_VERSION) {
    latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
    return;
  }
  const uint32_t faults = dream_v3_load_acquire(&v3->faults);
  if (faults & DREAM_V3_DDC_FAULT_ADC)
    latch_fault(DREAM_CH32_IO_FAULT_ADC_DMA);
  if (faults & DREAM_V3_DDC_FAULT_RING)
    latch_fault(DREAM_CH32_IO_FAULT_IQ_OVERRUN);
  if (faults & DREAM_V3_DDC_FAULT_DEADLINE)
    latch_fault(DREAM_CH32_IO_FAULT_DDC_DEADLINE);
  const uint32_t produced = dream_v3_load_acquire(&v3->produced_pairs);
  uint32_t consumed = io.v3_consumed_pairs;
  if (produced == consumed)
    return;

  const uint32_t read = atomic_load(&io.iq_consumed);
  uint32_t written = atomic_load(&io.iq_produced);
  uint32_t moved = 0;
  while (consumed != produced) {
    const uint32_t free_pairs = kIqRingPairs - (written - read);
    if (free_pairs == 0u)
      break;
    const uint32_t src_contiguous =
        DREAM_V3_DDC_RING_PAIRS - (consumed & DREAM_V3_DDC_RING_MASK);
    size_t dst_contiguous = 0;
    uint32_t *const destination = iq_span(written, &dst_contiguous);
    uint32_t chunk = produced - consumed;
    if (chunk > src_contiguous)
      chunk = src_contiguous;
    if (chunk > dst_contiguous)
      chunk = dst_contiguous;
    if (chunk > free_pairs)
      chunk = free_pairs;
    dream_ch32_rf_ddc_channel_filter(
        &io.ddc,
        reinterpret_cast<const int16_t *>(DREAM_V3_DDC_RING_BASE +
                                          4u * (consumed &
                                                DREAM_V3_DDC_RING_MASK)),
        chunk,
        reinterpret_cast<int16_t *>(destination));
    if (moved == 0u && (v3->completed_blocks & 255u) == 0u)
      sample_iq_health(reinterpret_cast<const int16_t *>(destination), chunk);
    consumed += chunk;
    written += chunk;
    moved += chunk;
    atomic_store(&io.iq_produced, written);
  }
  io.v3_consumed_pairs = consumed;
  dream_v3_store_release(&v3->consumed_pairs, consumed);
  if (moved != 0u) {
    update_max(&io.iq_max_queued, written - read);
    io.ddc_output_pairs += moved;
    /* Front-end counters and the V3F ISR budget mirror into telemetry so the
       live image reports the split pipeline through one schema. */
    io.ddc.cic_clip_samples = v3->cic_clip_samples;
    io.ddc.resampler_clip_samples = v3->resampler_clip_samples;
    if (v3->dropped_pairs != 0u)
      io.ddc_dropped_pairs = v3->dropped_pairs;
    if (v3->max_isr_cycles > io.ddc_max_block_cycles)
      io.ddc_max_block_cycles = v3->max_isr_cycles;
    io.adc_raw_samples = v3->completed_blocks * kAdcSamplesPerBank;
    io.adc_completed = v3->completed_blocks;
  }
}
#endif

extern "C" void DMA1_Channel5_IRQHandler(void)
    __attribute__((interrupt("machine")));
extern "C" void DMA1_Channel5_IRQHandler(void) {
  mark_v5f_wakeup();
  const uint32_t pending =
      DMA1->INTFR & (DMA1_IT_TE5 | DMA1_IT_HT5 | DMA1_IT_TC5);
  DMA1->INTFCR = pending;
  if (pending & DMA1_IT_TE5) {
    disable_pcm_output(DREAM_CH32_IO_FAULT_PCM_DMA);
    return;
  }
  if (pending & (DMA1_IT_HT5 | DMA1_IT_TC5)) {
    const uint32_t now = cycle_count();
    if (io.pcm_last_dma_cycle != 0 &&
        (pending & (DMA1_IT_HT5 | DMA1_IT_TC5)) != (DMA1_IT_HT5 | DMA1_IT_TC5))
      io.latched.pcm_half_cycles = now - io.pcm_last_dma_cycle;
    io.pcm_last_dma_cycle = now;
  }
  if (pending & DMA1_IT_HT5) {
    const uint32_t completed = atomic_load(&io.pcm_completed) + 1u;
    atomic_store(&io.pcm_completed, completed);
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
    if ((pending & (DMA1_IT_HT5 | DMA1_IT_TC5)) !=
        (DMA1_IT_HT5 | DMA1_IT_TC5))
      pump_dac_pcm();
#endif
    /* Counters are modulo 2^32.  Subtraction, unlike an ordered comparison,
       stays correct when produced wraps from UINT32_MAX to zero. */
    if (atomic_load(&io.pcm_produced) - completed == 0u) {
      ++io.pcm_underruns;
      __atomic_fetch_or(&io.latched.pcm_output_errors,
                        DREAM_CH32_IO_FAULT_PCM_UNDERRUN, __ATOMIC_RELAXED);
      /* Stop before stale PCM wraps around. The next sink call refills both
         halves and restarts cleanly; the underrun remains latched. */
      pcm_i2s->CTLR2 &= static_cast<uint16_t>(~SPI_I2S_DMAReq_Tx);
      pcm_i2s->I2SCFGR &= static_cast<uint16_t>(~UINT16_C(0x0400));
      DMA1_Channel5->CFGR &= static_cast<uint16_t>(~DMA_CFGR1_EN);
      io.pcm_started = 0;
      io.pcm_restart_pending = 1;
      return;
    }
  }
  if (pending & DMA1_IT_TC5) {
    const uint32_t completed = atomic_load(&io.pcm_completed) + 1u;
    atomic_store(&io.pcm_completed, completed);
#ifdef DREAM_CH32_ASYNC_DAC_AUDIO
    if ((pending & (DMA1_IT_HT5 | DMA1_IT_TC5)) !=
        (DMA1_IT_HT5 | DMA1_IT_TC5))
      pump_dac_pcm();
#endif
    if (atomic_load(&io.pcm_produced) - completed == 0u) {
      ++io.pcm_underruns;
      __atomic_fetch_or(&io.latched.pcm_output_errors,
                        DREAM_CH32_IO_FAULT_PCM_UNDERRUN, __ATOMIC_RELAXED);
      pcm_i2s->CTLR2 &= static_cast<uint16_t>(~SPI_I2S_DMAReq_Tx);
      pcm_i2s->I2SCFGR &= static_cast<uint16_t>(~UINT16_C(0x0400));
      DMA1_Channel5->CFGR &= static_cast<uint16_t>(~DMA_CFGR1_EN);
      io.pcm_started = 0;
      io.pcm_restart_pending = 1;
    }
  }
}
