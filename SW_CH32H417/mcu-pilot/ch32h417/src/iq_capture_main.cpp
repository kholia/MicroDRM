// Diagnostic: continuous IQ from the live ADC/DDC path, before DREAM input.
#include "dream_ch32_audio_io.h"
#include "dream_ch32_allocator.h"
#include "debug.h"
#include "ch32h417_usbfs_device.h"
#include "ch32h417_iwdg.h"
#include "UART.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

extern "C" volatile uint32_t usb_diag[16] = {};
extern "C" uint8_t __dream_heap_start[], __dream_heap_end[];
extern "C" void __libc_init_array(void);

namespace {
constexpr uint32_t kPairs = 512;
constexpr uint32_t kBlocks = 5625; // Sixty seconds at 48 ksps.
constexpr uint32_t kRate = 48000;
#ifndef DREAM_CH32_RF_TUNE_HZ
#define DREAM_CH32_RF_TUNE_HZ 1000000u
#endif
uint32_t cycles() {
  uint32_t value;
  __asm__ volatile("csrr %0, cycle" : "=r"(value));
  return value;
}
bool wait_endpoint() {
  const uint32_t started = cycles();
  while (Uart.USB_Up_IngFlag) {
    IWDG_ReloadCounter();
    if (!USBFS_DevEnumStatus || cycles() - started > SystemCoreClock * 2u)
      return false;
  }
  return USBFS_DevEnumStatus != 0;
}
bool send_bytes(const void *buffer, size_t bytes) {
  const uint8_t *data = static_cast<const uint8_t *>(buffer);
  while (bytes) {
    if (!wait_endpoint()) return false;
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
  return wait_endpoint();
}
uint32_t crc32(const void *buffer, size_t bytes) {
  uint32_t crc = UINT32_MAX;
  const uint8_t *data = static_cast<const uint8_t *>(buffer);
  while (bytes--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
bool requested() {
  if (!Uart.Tx_RemainNum) return false;
  NVIC_DisableIRQ(USBFS_IRQn);
  const uint16_t slot = Uart.Tx_DealNum;
  bool capture = false;
  for (unsigned i = 0; i < Uart.Tx_PackLen[slot]; ++i)
    capture |= UART_Tx_Buf[slot * DEF_USB_FS_PACK_LEN + i] == 'c';
  Uart.Tx_DealNum = (slot + 1) % DEF_UARTx_TX_BUF_NUM_MAX;
  --Uart.Tx_RemainNum;
  if (Uart.USB_Down_StopFlag && Uart.Tx_RemainNum < DEF_UARTx_TX_BUF_NUM_MAX - 2) {
    USBFSD->UEP2_RX_CTRL = (USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
                          USBFS_UEP_R_RES_ACK;
    Uart.USB_Down_StopFlag = 0;
  }
  NVIC_EnableIRQ(USBFS_IRQn);
  return capture;
}
bool frame(uint32_t sequence, const int16_t *samples, uint32_t pairs,
           uint32_t flags) {
  const uint32_t header[8] = {0x32334843, 0x31305149, sequence, pairs, kRate,
      DREAM_CH32_RF_TUNE_HZ, flags, crc32(samples, pairs * 4u)};
  return send_bytes(header, sizeof(header)) && send_bytes(samples, pairs * 4u);
}
}

int main() {
  dream_ch32_audio_io_stack_watermark_init();
  dream_ch32_allocator_init(__dream_heap_start,
      static_cast<size_t>(__dream_heap_end - __dream_heap_start));
  __libc_init_array();
  SystemAndCoreClockUpdate();
  Delay_Init();
  RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | RCC_HB2Periph_GPIOA, ENABLE);
  UART_ParaInit(1);
  USBFS_RCC_Init();
  NVIC_SetPriority(USBFS_IRQn, 0);
  USBFS_Device_Init(ENABLE);
  const int init = dream_ch32_audio_io_init(kRate, DREAM_CH32_RF_TUNE_HZ);
  while (!requested()) IWDG_ReloadCounter();
  alignas(4) int16_t samples[2 * kPairs];
  uint32_t sequence = 0;
  int result = init;
  if (result == 0) {
    for (; sequence < kBlocks; ++sequence) {
      result = dream_ch32_audio_io_iq_source(samples, 2 * kPairs, nullptr);
      if (result != 0) break;
      if (!frame(sequence, samples, kPairs, 0)) {
        result = -3;
        break;
      }
    }
  }
  dream_ch32_audio_io_stop();
  dream_ch32_audio_io_telemetry telemetry{};
  dream_ch32_audio_io_get_telemetry(&telemetry);
  frame(sequence, nullptr, 0,
        telemetry.fault_flags | (result != 0 ? UINT32_C(0x80000000) : 0u));
  // A diagnostic capture is finite. Reset before requesting another one.
  for (;;) IWDG_ReloadCounter();
}
