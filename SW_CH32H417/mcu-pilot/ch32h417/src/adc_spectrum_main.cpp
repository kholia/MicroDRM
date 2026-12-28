// Finite PA3 ADC capture using the live receiver's clock/calibration setup.
// The DMA buffer is frozen before USB transfer; no decoder or DDC is linked.
#include "debug.h"
#include "ch32h417_usbfs_device.h"
#include "ch32h417_iwdg.h"
#include "UART.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#ifndef DREAM_CH32_SPECTRUM_ADC_RATE
#define DREAM_CH32_SPECTRUM_ADC_RATE 2000000
#endif
#ifndef DREAM_CH32_SPECTRUM_ADC_PGA
#define DREAM_CH32_SPECTRUM_ADC_PGA 1
#endif
#ifndef DREAM_CH32_SPECTRUM_ADC_DC_PROBE
#define DREAM_CH32_SPECTRUM_ADC_DC_PROBE 0
#endif
#ifndef DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE
#define DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE 0
#endif
#if DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE < 0 || DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE > 3
#error "ADC comparison selects normal (0), offset (1), timing (2), or rate (3)"
#endif
#if DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE && (DREAM_CH32_SPECTRUM_ADC_DC_PROBE != 3 || DREAM_CH32_SPECTRUM_ADC_PGA != 1)
#error "Calibration comparison requires the slow PA3 probe at gain x1"
#endif
#if DREAM_CH32_SPECTRUM_ADC_DC_PROBE != 0 && DREAM_CH32_SPECTRUM_ADC_DC_PROBE != 3 && DREAM_CH32_SPECTRUM_ADC_DC_PROBE != 17
#error "DC probe selects PA3 (3), internal reference (17), or normal RF (0)"
#endif
#if DREAM_CH32_SPECTRUM_ADC_PGA != 1 && DREAM_CH32_SPECTRUM_ADC_PGA != 4
#error "Spectrum ADC PGA must be 1 or 4"
#endif
extern "C" volatile uint32_t usb_diag[16] = {};
namespace {
constexpr bool kDcProbe = DREAM_CH32_SPECTRUM_ADC_DC_PROBE != 0;
constexpr uint32_t kSamples = kDcProbe && DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE != 3
    ? 512 : 16384;
constexpr uint32_t kRate = kDcProbe ? 10000 : DREAM_CH32_SPECTRUM_ADC_RATE;
constexpr uint8_t kChannel = kDcProbe ? DREAM_CH32_SPECTRUM_ADC_DC_PROBE : ADC_Channel_3;
constexpr uint32_t kPeripheralTimeoutCycles = 40000000;
__attribute__((section(".dma_buffers"), aligned(32)))
uint16_t raw[kSamples];
uint32_t sequence;
uint32_t cycle_count() {
  uint32_t cycles;
  __asm__ volatile("csrr %0, cycle" : "=r"(cycles));
  return cycles;
}
void keep_watchdog() { IWDG_ReloadCounter(); }
bool calibrate_adc(ADC_TypeDef *adc) {
  ADC_Cmd(adc, ENABLE);
  ADC_BufferCmd(adc, DISABLE);
  Delay_Us(100);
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
  /* The regular ADC's documented high-speed path uses the 480 MHz USBHS PLL
     divided by six. The board bootstrap selects the 25 MHz HSE, so retain
     that source here even though USB itself is unused. */
  RCC->PLLCFGR2 &= ~RCC_USBHSPLL_REFSEL;
  RCC->PLLCFGR2 &= ~RCC_USBHSPLLSRC;
  RCC->CTLR |= RCC_USBHS_PLLON;
  for (uint32_t timeout = 10000000u; timeout != 0; --timeout) {
    if ((RCC->CTLR & RCC_USBHS_PLLRDY) != 0)
      return true;
  }
  return false;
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
  // Calibrate with >=1 us sampling, independently of the RF sample interval.
  ADC_RegularChannelConfig(ADC1, kChannel, 1, ADC_SampleTime_CyclesMode7);
  ADC_SMP_ModeConfig(ADC1, kChannel, ADC_SMP_CFG_MODE0);
  ADC_LowPowerModeCmd(ADC1, DISABLE);
  if (!calibrate_adc(ADC1))
    return false;
  // TSVREFE forces the input buffer on, so enable it only after calibration.
  if (kChannel == ADC_Channel_17) ADC_TempSensorVrefintCmd(ENABLE);
  if (!kDcProbe) {
    ADC_RegularChannelConfig(ADC1, kChannel, 1, ADC_SampleTime_CyclesMode5);
    ADC_SMP_ModeConfig(ADC1, kChannel, ADC_SMP_CFG_MODE1);
  }
#if DREAM_CH32_SPECTRUM_ADC_PGA == 4
  /* WCH requires x1 during calibration and BUFEN for the ADC's internal
     input PGA. This diagnostic checks whether x4 can use the present bias
     and strong-blocker level without clipping. */
  ADC_BufferCmd(ADC1, ENABLE);
  ADC1->CTLR1 = (ADC1->CTLR1 & ~ADC_PGA) | ADC_Pga_4;
#endif
  if (!kDcProbe) RCC_ADCUSBHSPLLCLKAsSourceConfig(RCC_USBHS_Div6);
  ADC_DMACmd(ADC1, ENABLE);
  ADC_ExternalTrigConvCmd(ADC1, ENABLE);
  return true;
}

void init_timer_dma() {
  RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM3, ENABLE);
  TIM_DeInit(TIM3);
  TIM_TimeBaseInitTypeDef timer{};
  timer.TIM_Prescaler = 0;
  timer.TIM_CounterMode = TIM_CounterMode_Up;
  timer.TIM_Period = HCLKClock / kRate - 1;
  timer.TIM_ClockDivision = TIM_CKD_DIV1;
  TIM_TimeBaseInit(TIM3, &timer);
  TIM_SelectOutputTrigger(TIM3, TIM_TRGOSource_Update);
  RCC_HBPeriphClockCmd(RCC_HBPeriph_DMA1, ENABLE);
  DMA_DeInit(DMA1_Channel1);
  DMA_InitTypeDef dma{};
  dma.DMA_PeripheralBaseAddr = reinterpret_cast<uint32_t>(&ADC1->RDATAR);
  dma.DMA_Memory0BaseAddr = reinterpret_cast<uint32_t>(raw);
  dma.DMA_DIR = DMA_DIR_PeripheralSRC;
  dma.DMA_BufferSize = kSamples;
  dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
  dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
  dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
  dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
  dma.DMA_Mode = DMA_Mode_Normal;
  dma.DMA_Priority = DMA_Priority_VeryHigh;
  dma.DMA_M2M = DMA_M2M_Disable;
  dma.DMA_BufferMode = DMA_SingleBufferMode;
  DMA_Init(DMA1_Channel1, &dma);
  DMA_MuxChannelConfig(DMA_MuxChannel1, 0x78);
}
bool receive_capture_command() {
  if (!Uart.Tx_RemainNum) return false;
  NVIC_DisableIRQ(USBFS_IRQn);
  const uint16_t slot = Uart.Tx_DealNum;
  bool capture = false;
  for (unsigned i = 0; i < Uart.Tx_PackLen[slot]; ++i)
    capture |= UART_Tx_Buf[slot * DEF_USB_FS_PACK_LEN + i] == 'c';
  Uart.Tx_DealNum = (slot + 1) % DEF_UARTx_TX_BUF_NUM_MAX;
  --Uart.Tx_RemainNum;
  if (Uart.USB_Down_StopFlag &&
      Uart.Tx_RemainNum < DEF_UARTx_TX_BUF_NUM_MAX - 2) {
    USBFSD->UEP2_RX_CTRL = (USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
                          USBFS_UEP_R_RES_ACK;
    Uart.USB_Down_StopFlag = 0;
  }
  NVIC_EnableIRQ(USBFS_IRQn);
  return capture;
}
void send_bytes(const void *buffer, size_t bytes) {
  const auto *data = static_cast<const uint8_t *>(buffer);
  while (bytes) {
    while (!USBFS_DevEnumStatus || Uart.USB_Up_IngFlag) keep_watchdog();
    const size_t count = bytes < DEF_USBD_ENDP3_SIZE ? bytes : DEF_USBD_ENDP3_SIZE;
    NVIC_DisableIRQ(USBFS_IRQn);
    memcpy(USBFS_EP3_Buf, data, count);
    Uart.USB_Up_IngFlag = 1;
    USBFSD->UEP3_TX_LEN = count;
    USBFSD->UEP3_TX_CTRL = (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) |
                          USBFS_UEP_T_RES_ACK;
    NVIC_EnableIRQ(USBFS_IRQn);
    data += count;
    bytes -= count;
  }
  while (Uart.USB_Up_IngFlag) keep_watchdog();
}
uint32_t crc32(const void *buffer, size_t bytes) {
  uint32_t crc = UINT32_MAX;
  const auto *data = static_cast<const uint8_t *>(buffer);
  while (bytes--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
void capture_and_send() {
  uint32_t capture_rate = kRate;
  uint32_t capture_samples = kSamples;
#if DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE
  /* One calibration/boot for paired correction off/on measurements. Mode 1
     alternates PA3/VREFINT; modes 2/3 add acquisition and trigger profiles. */
  uint32_t profile = (sequence / 2u) %
      (DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE == 2 ? 8u : 2u);
#if DREAM_CH32_SPECTRUM_ADC_CAL_COMPARE == 3
  const uint32_t rate_profile = (sequence / 2u) % 6u;
  const uint8_t rate_profiles[] = {2, 2, 3, 5, 6, 1};
  profile = rate_profiles[rate_profile];
  capture_rate = rate_profile == 0u || rate_profile == 5u ? 10000u : 2000000u;
  capture_samples = capture_rate == 10000u ? 512u : 16384u;
  TIM_SetAutoreload(TIM3, HCLKClock / capture_rate - 1u);
#endif
  const uint8_t channel = profile == 1u ? ADC_Channel_17 : ADC_Channel_3;
  const bool slow = profile < 2u || profile == 7u;
  const bool long_sample = slow || profile == 4u;
  const bool medium_sample = profile == 3u || profile == 6u;
  // VREFINT overrides BUFEN. Release that override for true PA3 off tests.
  ADC_TempSensorVrefintCmd(channel == ADC_Channel_17 ? ENABLE : DISABLE);
  ADC_BufferCmd(ADC1, profile >= 5u ? ENABLE : DISABLE);
  RCC_ADCUSBHSPLLCLKAsSourceConfig(slow ? RCC_USBHS_Div36 : RCC_USBHS_Div6);
  ADC_RegularChannelConfig(ADC1, channel, 1, long_sample
      ? ADC_SampleTime_CyclesMode7 : (medium_sample
      ? ADC_SampleTime_CyclesMode2 : ADC_SampleTime_CyclesMode5));
  ADC_SMP_ModeConfig(ADC1, channel,
      long_sample ? ADC_SMP_CFG_MODE0 : ADC_SMP_CFG_MODE1);
  ADC_HD_CalibrationCmd(ADC1, (sequence & 1u) ? ENABLE : DISABLE);
  Delay_Us(100);
#endif
  const size_t capture_bytes = capture_samples * sizeof(raw[0]);
  memset(raw, 0, capture_bytes);
  DMA_Cmd(DMA1_Channel1, DISABLE);
  DMA1_Channel1->CNTR = capture_samples;
  DMA1_Channel1->MADDR = reinterpret_cast<uint32_t>(raw);
  DMA_ClearITPendingBit(DMA1, DMA1_IT_GL1);
  TIM_SetCounter(TIM3, 0);
  DMA_Cmd(DMA1_Channel1, ENABLE);
  const uint32_t started = cycle_count();
  TIM_Cmd(TIM3, ENABLE);
  uint32_t flags = 0;
  while (!(DMA1->INTFR & DMA1_IT_TC1)) {
    if ((DMA1->INTFR & DMA1_IT_TE1) ||
        cycle_count() - started > SystemCoreClock / 10) {
      flags = 1;
      break;
    }
  }
  const uint32_t elapsed = cycle_count() - started;
  TIM_Cmd(TIM3, DISABLE);
  DMA_Cmd(DMA1_Channel1, DISABLE);
  uint32_t minimum = 4095, maximum = 0, sum = 0, rails = 0;
  for (uint32_t i = 0; i < capture_samples; ++i) {
    const uint16_t value = raw[i];
    if (value < minimum) minimum = value;
    if (value > maximum) maximum = value;
    sum += value;
    rails += value <= 16 || value >= 4079;
  }
  // Match the existing STM32 H7SPEC1 framing; the reserved word carries
  // core_hz so the host can independently report actual DMA capture cadence.
  uint32_t header[16] = {0x50533748, 0x00314345, 64, 1, ++sequence, capture_rate,
    capture_samples, 12, minimum, maximum, (sum + capture_samples / 2) / capture_samples,
    rails, elapsed, crc32(raw, capture_bytes), flags, SystemCoreClock};
  static_assert(sizeof(header) == 64, "spectrum frame header size");
  send_bytes(header, sizeof(header));
  send_bytes(raw, capture_bytes);
  // A short packet ends the host's final CDC read URB. Both the header and
  // payload are multiples of 64, so explicitly terminate this frame with ZLP.
  NVIC_DisableIRQ(USBFS_IRQn);
  Uart.USB_Up_IngFlag = 1;
  USBFSD->UEP3_TX_LEN = 0;
  USBFSD->UEP3_TX_CTRL = (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) |
                        USBFS_UEP_T_RES_ACK;
  NVIC_EnableIRQ(USBFS_IRQn);
  while (Uart.USB_Up_IngFlag) keep_watchdog();
}
} // namespace
int main() {
  SystemAndCoreClockUpdate();
  Delay_Init();
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | RCC_HB2Periph_GPIOA, ENABLE);
  UART_ParaInit(1);
  USBFS_RCC_Init();
  USBFS_Device_Init(ENABLE);
  if (SystemCoreClock != 400000000 || HCLKClock != 100000000 || !init_rf_adc())
    for (;;) keep_watchdog();
  init_timer_dma();
  for (;;) {
    keep_watchdog();
    if (receive_capture_command()) capture_and_send();
  }
}
