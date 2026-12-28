/* V3F DDC front end: owns ADC1/TIM3/DMA1_Channel1 and runs the NCO mixer and
 * rational resampler at the ADC block rate, shipping 48 ksps pre-channel-
 * filter I/Q pairs to the V5F receiver through the fixed SHARED ring
 * (dream_ch32_v3_ddc_link.h). The V5F keeps the channel FIR, DREAM, xHE-AAC,
 * and the I2S sink. Link_v3f_ddc.ld places code/data/ring/stack in native
 * RAM_CODE, tables in flash, and the ADC DMA buffer in SHARED. The DREAM
 * heap is not carved down.
 *
 * Real-time contract: one DMA TC interrupt per bank. Measured ISR
 * cost is latched in the shared control block. */

#include "ch32h417.h"
#include "dream_ch32_rf_ddc.h"
#include "dream_ch32_v3_ddc_link.h"

#include <stdint.h>

/* Use the same RF parameters as the combined image. */
#define V3_ADC_SAMPLE_RATE DREAM_CH32_RF_ADC_SAMPLE_RATE
#define V3_INPUT_STRIDE DREAM_CH32_RF_INPUT_STRIDE
#define V3_ADC_BANK_SAMPLES DREAM_CH32_RF_DMA_BLOCK_SAMPLES
#define V3_TUNE_HZ DREAM_CH32_RF_TUNE_HZ
#define V3_MAX_OUTPUT_PAIRS 20u
#ifndef DREAM_CH32_ADC_BUFFERED
#define DREAM_CH32_ADC_BUFFERED 0
#endif
#ifndef DREAM_CH32_ADC_SAMPLE_TIME
#define DREAM_CH32_ADC_SAMPLE_TIME ADC_SampleTime_CyclesMode5
#endif
#ifndef DREAM_CH32_ADC_DISABLE_HW_CAL
#define DREAM_CH32_ADC_DISABLE_HW_CAL 0
#endif
#ifndef DREAM_CH32_ADC_CAL_VOLTAGE
#define DREAM_CH32_ADC_CAL_VOLTAGE 1
#endif
#if DREAM_CH32_ADC_CAL_VOLTAGE != 0 && DREAM_CH32_ADC_CAL_VOLTAGE != 1
#error "ADC calibration voltage selects 0.3 Vref (0) or 0.5 Vref (1)"
#endif

/* Double buffering allows isolated deadline spikes. Halt before DMA
   can overwrite the bank being processed, at 1.5625 bank intervals. */
#define V3_ISR_CYCLE_BUDGET \
  ((SystemCoreClock / (V3_ADC_SAMPLE_RATE / V3_ADC_BANK_SAMPLES)) * 25u / 16u)

extern uint32_t HCLKClock;
extern uint32_t SystemCoreClock;

/* The image links -nostdlib; the DDC init only needs these two. */
void *memset(void *destination, int value, size_t count) {
  uint8_t *out = (uint8_t *)destination;
  while (count--)
    *out++ = (uint8_t)value;
  return destination;
}

void *memcpy(void *destination, const void *source, size_t count) {
  uint8_t *out = (uint8_t *)destination;
  const uint8_t *in = (const uint8_t *)source;
  while (count--)
    *out++ = *in++;
  return destination;
}

void *memmove(void *destination, const void *source, size_t count) {
  volatile uint8_t *out = (volatile uint8_t *)destination;
  const volatile uint8_t *in = (const volatile uint8_t *)source;
  if (out <= in) {
    for (size_t i = 0; i < count; ++i)
      out[i] = in[i];
  } else {
    while (count != 0u) {
      --count;
      out[count] = in[count];
    }
  }
  return destination;
}

static dream_ch32_rf_ddc ddc;
/* Preserve the linker-owned DMA reservation with shorter transfers. */
enum { ADC_BANK_CAPACITY = 800 };
_Static_assert(V3_ADC_BANK_SAMPLES <= ADC_BANK_CAPACITY, "ADC bank exceeds DMA storage");
static uint16_t adc_bank[2][ADC_BANK_CAPACITY]
    __attribute__((section(".v3_adc_dma"), aligned(32)));
static int16_t isr_scratch[2 * V3_MAX_OUTPUT_PAIRS];
static volatile uint32_t deadline_misses;
static volatile uint32_t capture_running;
static volatile uint32_t adc_ready;
/* Retain the hardware calibration result for debugger inspection. Read it
   before normal conversions replace RDATAR; never use it as RF sample data. */
volatile uint32_t dream_v3_adc_calibration_code;
static uint32_t last_irq_start;

extern uint32_t dream_v3_cycle_now(void);
uint32_t dream_v3_cycle_now(void) {
  /* V3F's cycle CSR stayed zero on this board. Use the same core-clock
     SysTick0 timebase as the SDK V3F CoreMark port instead. */
  return (uint32_t)SysTick0->CNT;
}

static void fail_latch(uint32_t bit) {
  dream_v3_ddc_control *const ctrl = DREAM_V3_DDC_CTRL_C;
  dream_v3_store_release(&ctrl->faults, ctrl->faults | bit);
  capture_running = 0;
  DMA1_Channel1->CFGR &= (uint16_t)~DMA_CFGR1_EN;
  TIM3->CTLR1 &= (uint16_t)~TIM_CEN;
}

static void stop_capture(void) {
  capture_running = 0;
  DMA1_Channel1->CFGR &= (uint16_t)~DMA_CFGR1_EN;
  TIM3->CTLR1 &= (uint16_t)~TIM_CEN;
}

__attribute__((interrupt("machine")))
void DMA1_Channel1_IRQHandler(void) {
  const uint32_t pending = DMA1->INTFR & (DMA1_IT_TE1 | DMA1_IT_TC1);
  DMA1->INTFCR = pending;
  if (!capture_running)
    return;
  if (pending & DMA1_IT_TE1) {
    fail_latch(DREAM_V3_DDC_FAULT_ADC);
    return;
  }
  if (!(pending & DMA1_IT_TC1))
    return;

  dream_v3_ddc_control *const ctrl = DREAM_V3_DDC_CTRL_C;
  const uint32_t started = dream_v3_cycle_now();
  const uint32_t block = ctrl->completed_blocks;
#if V3_ADC_SAMPLE_RATE != 2000000u
  /* SDK double-buffer mode updates bit 16 as each bank becomes active. */
  const uint32_t active_bank = DMA1_Channel1->CFGR & DMA_DoubleBufferMode_Memory_1;
  if ((active_bank != 0u) == ((block & 1u) != 0u)) {
    fail_latch(DREAM_V3_DDC_FAULT_DEADLINE);
    return;
  }
#endif
  if (last_irq_start != 0u)
    ctrl->block_interval_cycles = started - last_irq_start;
  last_irq_start = started;

  const uint32_t write = ctrl->produced_pairs;
  const uint32_t read = dream_v3_load_acquire(&ctrl->consumed_pairs);
  const uint32_t free_pairs =
      DREAM_V3_DDC_RING_PAIRS - (write - read);
  if (free_pairs < V3_MAX_OUTPUT_PAIRS) {
    ++ctrl->dropped_pairs;
    fail_latch(DREAM_V3_DDC_FAULT_RING);
    return;
  }

  /* Direct ring writes only when the block cannot cross the ring boundary;
     otherwise stage in .bss scratch and copy, exactly like the V5F
     monolithic ISR. */
  const uint32_t ring_offset = write & DREAM_V3_DDC_RING_MASK;
  const int crosses =
      ring_offset + V3_MAX_OUTPUT_PAIRS > DREAM_V3_DDC_RING_PAIRS;
  int16_t *const output =
      crosses ? isr_scratch
              : (int16_t *)(DREAM_V3_DDC_RING_BASE + 4u * ring_offset);
  const size_t pairs = dream_ch32_rf_ddc_process_frontend(
      &ddc, adc_bank[block & 1u], V3_ADC_BANK_SAMPLES, output,
      V3_MAX_OUTPUT_PAIRS);
  if ((block & 255u) == 0u) {
    uint32_t minimum = 4095u, maximum = 0u, sum = 0u, near_rail = 0u;
    /* A stride of seven samples all phases of the stride-8 or five-phase
       mixer without aliasing its carrier into the bias estimate. */
    const uint32_t health_samples = V3_ADC_BANK_SAMPLES / 8u;
    for (uint32_t i = 0; i < health_samples; ++i) {
      const uint32_t sample = adc_bank[block & 1u][i * 7u] & 0x0fffu;
      if (sample < minimum) minimum = sample;
      if (sample > maximum) maximum = sample;
      sum += sample;
      near_rail += sample <= 16u || sample >= 4079u;
    }
    ctrl->adc_range = minimum | (maximum << 16);
    ctrl->adc_bias = (sum + health_samples / 2u) / health_samples |
                     (near_rail << 16);
  }
#if V3_ADC_SAMPLE_RATE != 2000000u
  const uint32_t bank_read_cycles = dream_v3_cycle_now() - started;
  if ((DMA1_Channel1->CFGR & DMA_DoubleBufferMode_Memory_1) != active_bank ||
      (DMA1->INTFR & (DMA1_IT_TC1 | DMA1_IT_TE1)) != 0u) {
    if (bank_read_cycles > ctrl->max_isr_cycles)
      ctrl->max_isr_cycles = bank_read_cycles;
    fail_latch(DREAM_V3_DDC_FAULT_DEADLINE);
    return;
  }
#endif
  if (pairs != 0u && crosses) {
    int16_t *const ring = (int16_t *)DREAM_V3_DDC_RING_BASE;
    for (uint32_t i = 0; i < 2u * pairs; ++i) {
      const uint32_t slot = (write + i / 2u) & DREAM_V3_DDC_RING_MASK;
      ring[2u * slot + (i & 1u)] = isr_scratch[i];
    }
  }

  dream_v3_store_release(&ctrl->produced_pairs, write + pairs);
  ctrl->cic_clip_samples = ddc.cic_clip_samples;
  ctrl->resampler_clip_samples = ddc.resampler_clip_samples;
  ctrl->completed_blocks = block + 1u;

  const uint32_t elapsed = dream_v3_cycle_now() - started;
  if (elapsed > ctrl->max_isr_cycles)
    ctrl->max_isr_cycles = elapsed;
  if (elapsed > (uint32_t)V3_ISR_CYCLE_BUDGET) {
    ++deadline_misses;
    fail_latch(DREAM_V3_DDC_FAULT_DEADLINE);
  }
}

static int init_sample_timer(void) {
  uint16_t prescaler = 0;
  uint16_t period = 0;
  const uint32_t sample_rate = V3_ADC_SAMPLE_RATE;
  const uint32_t divider =
      (HCLKClock + sample_rate / 2u) / sample_rate;
  uint32_t p;
  for (p = 1; p <= 65536u && p <= divider; ++p) {
    if (divider % p == 0u && divider / p <= 65536u) {
      prescaler = (uint16_t)(p - 1u);
      period = (uint16_t)(divider / p - 1u);
      break;
    }
  }
  if (p > 65536u || p > divider)
    return -1;

  RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM3, ENABLE);
  TIM_DeInit(TIM3);
  TIM_TimeBaseInitTypeDef timer;
  timer.TIM_Prescaler = prescaler;
  timer.TIM_CounterMode = TIM_CounterMode_Up;
  timer.TIM_Period = period;
  timer.TIM_ClockDivision = TIM_CKD_DIV1;
  timer.TIM_RepetitionCounter = 0;
  TIM_TimeBaseInit(TIM3, &timer);
  TIM_ARRPreloadConfig(TIM3, ENABLE);
  TIM_SelectOutputTrigger(TIM3, TIM_TRGOSource_Update);
  return 0;
}

static int calibrate_adc(ADC_TypeDef *adc) {
  ADC_Cmd(adc, ENABLE);
  ADC_BufferCmd(adc, DISABLE);
  /* ADON must settle before reset/calibration (RM 11.2.2). This core runs
     from a cycle counter already initialized by main(). */
  const uint32_t started = dream_v3_cycle_now();
  while (dream_v3_cycle_now() - started < SystemCoreClock / 10000u) {
    __asm__ volatile("nop");
  }
  ADC_ResetCalibration(adc);
  uint32_t spin = 4000000u;
  while (ADC_GetResetCalibrationStatus(adc)) {
    if (--spin == 0u)
      return 0;
  }
  ADC_StartCalibration(adc);
  spin = 4000000u;
  while (ADC_GetCalibrationStatus(adc)) {
    if (--spin == 0u)
      return 0;
  }
  dream_v3_adc_calibration_code = adc->RDATAR & 0xffffu;
  return 1;
}

static int init_usbhs_pll(void) {
  RCC->PLLCFGR2 &= ~RCC_USBHSPLL_REFSEL;
  RCC->PLLCFGR2 &= ~RCC_USBHSPLLSRC;
  RCC->CTLR |= RCC_USBHS_PLLON;
  for (uint32_t timeout = 10000000u; timeout != 0u; --timeout) {
    if ((RCC->CTLR & RCC_USBHS_PLLRDY) != 0u)
      return 1;
  }
  return 0;
}

static int init_rf_adc(void) {
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_ADC1 | RCC_HB2Periph_GPIOA, ENABLE);
  if (!init_usbhs_pll())
    return -1;
  RCC_ADCCLKConfig(RCC_ADCCLKSource_USBHSPLL);
  RCC_ADCUSBHSPLLCLKAsSourceConfig(RCC_USBHS_Div36);

  GPIO_InitTypeDef gpio;
  gpio.GPIO_Pin = GPIO_Pin_3;
  gpio.GPIO_Mode = GPIO_Mode_AIN;
  gpio.GPIO_Speed = 0;
  GPIO_Init(GPIOA, &gpio);

  ADC_DeInit(ADC1);
  ADC_InitTypeDef adc;
  adc.ADC_Mode = ADC_Mode_Independent;
  adc.ADC_ScanConvMode = DISABLE;
  adc.ADC_ContinuousConvMode = DISABLE;
  adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_T3_TRGO;
  adc.ADC_DataAlign = ADC_DataAlign_Right;
  adc.ADC_NbrOfChannel = 1;
  adc.ADC_OutputBuffer = ADC_OutputBuffer_Disable;
  adc.ADC_Pga = ADC_Pga_1;
  ADC_Init(ADC1, &adc);
  /* Calibration requires >=1 us sampling. The live 3.5-cycle setting is
     only 0.263 us at 13.33 MHz, so calibrate with the slow sampling bank
     (239.5 cycles) and restore the RF setting afterward. */
  ADC_RegularChannelConfig(ADC1, ADC_Channel_3, 1,
                           ADC_SampleTime_CyclesMode7);
  ADC_SMP_ModeConfig(ADC1, ADC_Channel_3, ADC_SMP_CFG_MODE0);
  ADC_LowPowerModeCmd(ADC1, DISABLE);
#if DREAM_CH32_ADC_CAL_VOLTAGE == 0
  /* CAL_VOL=00 selects the manual's recommended 0.3 Vref reference. */
  ADC1->CTLR2 &= ~ADC_CalibrationVoltage_Mode3;
#endif
  if (!calibrate_adc(ADC1))
    return -1;
  ADC_RegularChannelConfig(ADC1, ADC_Channel_3, 1,
                           DREAM_CH32_ADC_SAMPLE_TIME);
  ADC_SMP_ModeConfig(ADC1, ADC_Channel_3, ADC_SMP_CFG_MODE1);
#if DREAM_CH32_ADC_DISABLE_HW_CAL
  /* CAL_AUTO subtracts the calibration offset from normal conversions.
     Isolate that correction when checking incorrect/clipped sample codes. */
  ADC_HD_CalibrationCmd(ADC1, DISABLE);
#endif
  // At 80 MHz, mode 2 gives 13.5 acquisition + 12.5 conversion cycles
  // (325 ns), within the 500 ns trigger period. Mode 5 retains 3.5 cycles.
#if DREAM_CH32_ADC_BUFFERED
  ADC_BufferCmd(ADC1, ENABLE);
#endif
  RCC_ADCUSBHSPLLCLKAsSourceConfig(RCC_USBHS_Div6);
  ADC_DMACmd(ADC1, ENABLE);
  ADC_ExternalTrigConvCmd(ADC1, ENABLE);
  return 0;
}

static void init_adc_dma(void) {
  RCC_HBPeriphClockCmd(RCC_HBPeriph_DMA1, ENABLE);
  DMA_DeInit(DMA1_Channel1);
  DMA_InitTypeDef dma;
  dma.DMA_PeripheralBaseAddr = (uint32_t)&ADC1->RDATAR;
  dma.DMA_Memory0BaseAddr = (uint32_t)adc_bank[0];
  dma.DMA_DIR = DMA_DIR_PeripheralSRC;
  dma.DMA_BufferSize = V3_ADC_BANK_SAMPLES;
  dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
  dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
  dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
  dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
  dma.DMA_Mode = DMA_Mode_Circular;
  dma.DMA_Priority = DMA_Priority_VeryHigh;
  dma.DMA_M2M = DMA_M2M_Disable;
  dma.DMA_BufferMode = DMA_DoubleBufferMode;
  dma.DMA_Memory1BaseAddr = (uint32_t)adc_bank[1];
  dma.DMA_DoubleBuffer_StartMemory = DMA_DoubleBufferMode_Memory_0;
  DMA_Init(DMA1_Channel1, &dma);
  DMA_MuxChannelConfig(DMA_MuxChannel1, 0x78);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL1);
  DMA_ITConfig(DMA1_Channel1, DMA_IT_TC | DMA_IT_TE, ENABLE);

  /* This is the split's core move: route the ADC DMA interrupt to the V3F.
     The V5F image must not enable this IRQ in its own NVIC. */
  NVIC_SetAllocateIRQ(DMA1_Channel1_IRQn, Core_ID_V3F);
  NVIC_SetPriority(DMA1_Channel1_IRQn, 1);
  NVIC_EnableIRQ(DMA1_Channel1_IRQn);
}

static void publish_control_block(void) {
  dream_v3_ddc_control *const ctrl = DREAM_V3_DDC_CTRL_C;
  ctrl->magic = DREAM_V3_DDC_MAGIC;
  ctrl->version = DREAM_V3_DDC_VERSION;
  ctrl->produced_pairs = 0;
  ctrl->consumed_pairs = 0;
  ctrl->completed_blocks = 0;
  ctrl->command = 0;
  ctrl->command_seq = 0;
  ctrl->command_ack = 0;
  ctrl->cic_clip_samples = 0;
  ctrl->resampler_clip_samples = 0;
  ctrl->dropped_pairs = 0;
  ctrl->request_tune_hz = V3_TUNE_HZ;
  ctrl->request_seq = 0;
  ctrl->applied_seq = 0;
  ctrl->adc_sample_rate = V3_ADC_SAMPLE_RATE;
  ctrl->input_stride = V3_INPUT_STRIDE;
#ifdef DREAM_CH32_RF_PREFILTER_8X
  ctrl->rf_filter_flags = DREAM_V3_DDC_FILTER_ALIAS17;
#else
  ctrl->rf_filter_flags = 0u;
#endif
  ctrl->cic_gain_shift = DREAM_CH32_RF_CIC_GAIN_SHIFT;
  ctrl->post_gain_shift = DREAM_CH32_RF_POST_GAIN_SHIFT;
  ctrl->adc_range = 0;
  ctrl->adc_bias = 0;
  ctrl->block_interval_cycles = 0;
  ctrl->max_isr_cycles = 0;
  ctrl->faults = 0;
}

/* ADC/DMA/timer bring-up is deferred until the V5F issues CMD_START: the V3F
   boots and would otherwise fill the 42.7 ms ring before the receiver exists,
   latch ring-full, and starve the shared watchdog into a reset loop. */
static void start_capture(void) {
  if (capture_running)
    return;
  if (!adc_ready) {
    if (init_rf_adc() != 0) {
      fail_latch(DREAM_V3_DDC_FAULT_ADC);
      return;
    }
    adc_ready = 1;
  }
  /* A STOP can leave DMA partway through either double-buffer bank. Restore
     its counter and memory selection before publishing the first new block. */
  init_adc_dma();
  capture_running = 1;
  DMA_Cmd(DMA1_Channel1, ENABLE);
  TIM_Cmd(TIM3, ENABLE);
}

static void stop_capture_cmd(void) {
  stop_capture();
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL1);
  NVIC_ClearPendingIRQ(DMA1_Channel1_IRQn);
  dream_v3_ddc_control *const ctrl = DREAM_V3_DDC_CTRL_C;
  if (dream_ch32_rf_ddc_init(&ddc, ctrl->request_tune_hz, 0) != 0) {
    fail_latch(DREAM_V3_DDC_FAULT_ADC);
    return;
  }
  ctrl->produced_pairs = 0;
  ctrl->consumed_pairs = 0;
  ctrl->completed_blocks = 0;
  ctrl->cic_clip_samples = 0;
  ctrl->resampler_clip_samples = 0;
  ctrl->dropped_pairs = 0;
  ctrl->max_isr_cycles = 0;
  last_irq_start = 0;
  dream_v3_store_release(&ctrl->faults, 0);
}

int main(void) {
  dream_v3_adc_calibration_code = 0;
  last_irq_start = 0;
  SystemInit();
  /* SDK SystemInit programs the clock tree but leaves HCLKClock zero.
     Populate both measured clock variables before sizing the ADC timer. */
  SystemAndCoreClockUpdate();
  SysTick0->CTLR = 0;
  SysTick0->CMP = UINT32_MAX;
  SysTick0->CNT = 0;
  SysTick0->CTLR = 0x0du; /* enable, core clock, auto-reload; no IRQ */
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_PWR, ENABLE);

  /* Boot-stage breadcrumbs, written to ctrl->reserved[1] as each stage
     completes: 1 published, 2 ddc_init, 3 timer, 4 dma, 5 loop entered. A
     frozen stage value is the V3F's dying breath, visible to the V5F. */
  publish_control_block();
  DREAM_V3_DDC_CTRL_C->reserved[1] = 1;
  if (dream_ch32_rf_ddc_init(&ddc, V3_TUNE_HZ, 0) != 0)
    for (;;)
      __asm__ volatile("wfi");
  DREAM_V3_DDC_CTRL_C->reserved[1] = 2;
  if (init_sample_timer() != 0)
    for (;;)
      __asm__ volatile("wfi");
  DREAM_V3_DDC_CTRL_C->reserved[1] = 3;

  init_adc_dma();
  DREAM_V3_DDC_CTRL_C->reserved[1] = 4;

  dream_v3_ddc_control *const ctrl = DREAM_V3_DDC_CTRL_C;
  uint32_t poll_heartbeat = 0;
  ctrl->reserved[1] = 5;
  __atomic_thread_fence(__ATOMIC_RELEASE);
  NVIC_WakeUp_V5F(0x00010000u);
  for (;;) {
    ctrl->reserved[0] = ++poll_heartbeat;
    const uint32_t command_seq = dream_v3_load_acquire(&ctrl->command_seq);
    if (command_seq != ctrl->command_ack) {
      const uint32_t command = ctrl->command;
      if (command == DREAM_V3_DDC_CMD_START) {
        start_capture();
      } else if (command == DREAM_V3_DDC_CMD_STOP) {
        stop_capture_cmd();
      }
      dream_v3_store_release(&ctrl->command_ack, command_seq);
    }
    const uint32_t request_seq = dream_v3_load_acquire(&ctrl->request_seq);
    if (request_seq != ctrl->applied_seq) {
      const uint32_t tune = ctrl->request_tune_hz;
      /* DDC state is also used by the DMA ISR: retune atomically with
         respect to this core's interrupts, not midway through a block. */
      __disable_irq();
      dream_ch32_rf_ddc_set_frequency(&ddc, tune);
      __enable_irq();
      dream_v3_store_release(&ctrl->applied_seq, request_seq);
    }
    if (!capture_running) {
      /* With capture stopped there is no interrupt source on this core, so
         wfi would sleep through the V5F's START command. Poll the mailboxes
         at a modest rate instead; the core has no other work while idle. */
      for (volatile uint32_t spin = 0; spin < 40000u; ++spin) {
        __asm__ volatile("nop");
      }
      continue;
    }
    __asm__ volatile("wfi");
  }
}
