#include "dream_esp32.h"
#include "dream_esp32_profile.h"
#include "dream_ch32_allocator.h"
#include "debug.h"
#include "fdk_ch32_allocator.h"
#include "ch32h417_usbfs_device.h"
#include "UART.h"
#ifdef DREAM_XHE_CODEC_FFMPEG
#include "dream_ch32_rf_ddc.h"
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern "C" uint8_t __fdk_fast_start[], __fdk_fast_end[];
extern "C" uint8_t __fdk_bulk_start[], __fdk_bulk_end[];
extern "C" uint8_t __dream_heap_start[], __dream_heap_end[];
extern "C" void __libc_init_array(void);
extern "C" int dream_ch32_snprintf(char *, size_t, const char *, ...);
#ifdef DREAM_XHE_CODEC_FFMPEG
extern "C" int32_t dream_ch32_ffmpeg_decode_debug[18];
#ifdef DREAM_CH32_VITERBI_PROFILE
extern "C" uint64_t dream_ch32_viterbi_phase_cycles[7];
extern "C" uint32_t dream_ch32_viterbi_butterfly_calls;
#endif
#endif

/* Shared with the portable machine-mode USB ISR wrapper. */
extern "C" volatile uint32_t usb_diag[16] = {};
extern "C" volatile uint32_t usb_zbb_probe_armed;
extern "C" volatile uint32_t usb_zbb_probe_trapped;

namespace {

constexpr size_t kPacketBytes = DEF_USB_FS_PACK_LEN;
constexpr uint32_t kPcmDumpStart = 3670016u;
constexpr uint32_t kPcmDumpEnd = 3932160u;
constexpr uint32_t kPcmDumpWindow = kPcmDumpEnd - kPcmDumpStart;
uint8_t rx_packet[kPacketBytes];
size_t rx_pos;
size_t rx_len;
uint32_t fixture_bytes;
uint32_t remaining_bytes;
uint32_t consumed_bytes;
uint32_t next_rx_report = 1024u * 1024u;
bool dump_pcm;
uint32_t pcm_dump_start = kPcmDumpStart;
uint64_t usb_input_wait_cycles;
uint64_t usb_output_cycles;

uint32_t cycle_count32() {
  uint32_t value;
  __asm volatile("csrr %0, cycle" : "=r"(value));
  return value;
}

bool probe_zbb_min_instruction() {
  const uint32_t lhs = UINT32_C(0x7fffffff);
  const uint32_t rhs = UINT32_C(0xfffffff0);
  uint32_t result = 0;
  usb_zbb_probe_trapped = 0;
  usb_zbb_probe_armed = 1;
  /* Keep the probe isolated from compiler code generation and ensure the
     illegal-instruction recovery advances by the known four-byte width. */
  __asm__ volatile(
      ".option push\n"
      ".option arch, +zbb\n"
      ".option norvc\n"
      "min %0, %1, %2\n"
      ".option pop\n"
      : "=r"(result) : "r"(lhs), "r"(rhs) : "memory");
  usb_zbb_probe_armed = 0;
  return usb_zbb_probe_trapped == 0 && result == rhs;
}

/* On this V5F, cycleh does not advance with cycle. Extend the 32-bit counter
   in software instead; USB refill/send calls sample it far more frequently
   than its 10.7-second wrap interval at 400 MHz. */
uint64_t cycle_count64() {
  static uint32_t previous;
  static uint64_t extended;
  static bool initialized;
  const uint32_t now = cycle_count32();
  if (initialized)
    extended += uint32_t(now - previous);
  else
    initialized = true;
  previous = now;
  return extended;
}

#ifdef DREAM_XHE_CODEC_FFMPEG
__attribute__((section(".dma_buffers"), aligned(32)))
uint16_t ddc_bench_adc[DREAM_CH32_RF_DMA_BLOCK_SAMPLES];
__attribute__((section(".dma_buffers"), aligned(32)))
int16_t ddc_bench_iq[2 * DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK];
__attribute__((section(".dma_buffers"), aligned(32)))
dream_ch32_rf_ddc ddc_bench_state;
uint64_t ddc_bench_cycles;
uint32_t ddc_bench_max_cycles;
uint32_t ddc_bench_output_pairs;

void benchmark_ddc() {
  for (size_t i = 0; i < DREAM_CH32_RF_DMA_BLOCK_SAMPLES; ++i)
    ddc_bench_adc[i] = uint16_t(2048 + int((i * 13u) & 31u) - 16);
  if (dream_ch32_rf_ddc_init(&ddc_bench_state, 783000u, 0) != 0)
    return;
  for (unsigned block = 0; block < 272; ++block) {
    const uint32_t started = cycle_count32();
    const size_t pairs = dream_ch32_rf_ddc_process(
        &ddc_bench_state, ddc_bench_adc, DREAM_CH32_RF_DMA_BLOCK_SAMPLES,
        ddc_bench_iq, DREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK);
    const uint32_t cycles = cycle_count32() - started;
    if (block >= 16) {
      ddc_bench_cycles += cycles;
      if (cycles > ddc_bench_max_cycles) ddc_bench_max_cycles = cycles;
      ddc_bench_output_pairs += uint32_t(pairs);
    }
  }
}

uint32_t benchmark_core_arithmetic() {
  const uint32_t started = cycle_count32();
  __asm volatile(
      "li t0, 1000000\n"
      "li t1, 0\n"
      "1:\n"
      ".rept 16\n"
      "addi t1, t1, 1\n"
      ".endr\n"
      "addi t0, t0, -1\n"
      "bnez t0, 1b\n"
      : : : "t0", "t1", "memory");
  return cycle_count32() - started;
}

__attribute__((section(".data.core_bench"), noinline))
uint32_t benchmark_core_arithmetic_ram() {
  const uint32_t started = cycle_count32();
  __asm volatile(
      "li t0, 1000000\n"
      "li t1, 0\n"
      "1:\n"
      ".rept 16\n"
      "addi t1, t1, 1\n"
      ".endr\n"
      "addi t0, t0, -1\n"
      "bnez t0, 1b\n"
      : : : "t0", "t1", "memory");
  return cycle_count32() - started;
}

#endif

struct PcmResult {
  uint64_t hash;
  uint32_t samples;
  uint32_t nonzero;
  uint32_t peak;
  uint32_t rate;
  uint32_t channels;
  bool prefix_sent;
  dream_esp32_status status;
};

PcmResult pcm;

uint32_t le32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

void usb_send(const uint8_t *data, size_t bytes) {
  const uint64_t started = cycle_count64();
  while (bytes != 0) {
    while (!USBFS_DevEnumStatus || Uart.USB_Up_IngFlag) {}
    const size_t count = bytes < DEF_USBD_ENDP3_SIZE ? bytes
                                                       : DEF_USBD_ENDP3_SIZE;
    NVIC_DisableIRQ(USBFS_IRQn);
    memcpy(USBFS_EP3_Buf, data, count);
    Uart.USB_Up_IngFlag = 1;
    USBFSD->UEP3_TX_LEN = static_cast<uint16_t>(count);
    USBFSD->UEP3_TX_CTRL =
        (USBFSD->UEP3_TX_CTRL & ~USBFS_UEP_T_RES_MASK) |
        USBFS_UEP_T_RES_ACK;
    NVIC_EnableIRQ(USBFS_IRQn);
    data += count;
    bytes -= count;
  }
  while (Uart.USB_Up_IngFlag) {}
  usb_output_cycles += cycle_count64() - started;
}

void usb_send_text(const char *text) {
  usb_send(reinterpret_cast<const uint8_t *>(text), strlen(text));
}

bool usb_refill_packet() {
  const uint64_t wait_started = cycle_count64();
  while (Uart.Tx_RemainNum == 0) {}
  usb_input_wait_cycles += cycle_count64() - wait_started;
  NVIC_DisableIRQ(USBFS_IRQn);
  if (Uart.Tx_RemainNum == 0) {
    NVIC_EnableIRQ(USBFS_IRQn);
    return false;
  }
  const uint16_t slot = Uart.Tx_DealNum;
  const uint16_t length = Uart.Tx_PackLen[slot];
  if (length > kPacketBytes) {
    NVIC_EnableIRQ(USBFS_IRQn);
    return false;
  }
  memcpy(rx_packet, &UART_Tx_Buf[slot * kPacketBytes], length);
  Uart.Tx_DealNum = (slot + 1) % DEF_UARTx_TX_BUF_NUM_MAX;
  --Uart.Tx_RemainNum;
  if (Uart.USB_Down_StopFlag &&
      Uart.Tx_RemainNum < DEF_UARTx_TX_BUF_NUM_MAX - 2) {
    USBFSD->UEP2_RX_CTRL =
        (USBFSD->UEP2_RX_CTRL & ~USBFS_UEP_R_RES_MASK) |
        USBFS_UEP_R_RES_ACK;
    Uart.USB_Down_StopFlag = 0;
  }
  NVIC_EnableIRQ(USBFS_IRQn);
  rx_pos = 0;
  rx_len = length;
  return length != 0;
}

void usb_read(uint8_t *data, size_t bytes) {
  while (bytes != 0) {
    if (rx_pos == rx_len && !usb_refill_packet()) continue;
    const size_t available = rx_len - rx_pos;
    const size_t count = bytes < available ? bytes : available;
    memcpy(data, rx_packet + rx_pos, count);
    data += count;
    bytes -= count;
    rx_pos += count;
  }
}

int read_iq(int16_t *samples, size_t sample_count, void *) {
  usb_diag[0] = 4;
  if (sample_count > remaining_bytes / sizeof(int16_t)) return 1;
  const size_t bytes = sample_count * sizeof(int16_t);
  usb_read(reinterpret_cast<uint8_t *>(samples), bytes);
  remaining_bytes -= static_cast<uint32_t>(bytes);
  consumed_bytes += static_cast<uint32_t>(bytes);
  if (consumed_bytes >= next_rx_report) {
    size_t heap_current = 0, heap_peak = 0, heap_fail = 0;
    dream_ch32_allocator_get_usage(&heap_current, &heap_peak, &heap_fail);
    char line[160];
    dream_ch32_snprintf(line, sizeof(line),
                        "RX bytes=%lu pcm=%lu/%lu audio=%lu/%lu/%lu/%lu "
                        "heap=%lu/%lu/%lu\n",
                        static_cast<unsigned long>(consumed_bytes),
                        static_cast<unsigned long>(pcm.samples),
                        static_cast<unsigned long>(pcm.nonzero),
                        static_cast<unsigned long>(pcm.status.audio_superframes),
                        static_cast<unsigned long>(pcm.status.audio_good_superframes),
                        static_cast<unsigned long>(pcm.status.audio_access_units),
                        static_cast<unsigned long>(pcm.status.audio_correct_access_units),
                        static_cast<unsigned long>(heap_current),
                        static_cast<unsigned long>(heap_peak),
                        static_cast<unsigned long>(heap_fail));
    usb_send_text(line);
    next_rx_report += 1024u * 1024u;
  }
  return 0;
}

int hash_pcm(const int16_t *samples, size_t count, uint32_t rate,
             uint32_t channels, void *) {
  if (dump_pcm) {
    const uint32_t begin = pcm.samples;
    const uint32_t end = begin + static_cast<uint32_t>(count);
    const uint32_t from = begin > pcm_dump_start ? begin : pcm_dump_start;
    const uint32_t dump_end = pcm_dump_start + kPcmDumpWindow;
    const uint32_t to = end < dump_end ? end : dump_end;
    if (from < to) {
      char line[80];
      const uint32_t bytes = (to - from) * sizeof(int16_t);
      dream_ch32_snprintf(line, sizeof(line),
                          "PCM_DUMP index=%lu bytes=%lu\n",
                          static_cast<unsigned long>(from),
                          static_cast<unsigned long>(bytes));
      usb_send_text(line);
      usb_send(reinterpret_cast<const uint8_t *>(samples + from - begin),
               bytes);
    }
  }
  if (!pcm.prefix_sent && count >= 16) {
    for (size_t start = 0; start + 16 <= count; ++start) {
      if (samples[start] == 0) continue;
      char line[256];
      size_t used = static_cast<size_t>(dream_ch32_snprintf(
          line, sizeof(line), "PCM_PREFIX index=%lu samples=",
          static_cast<unsigned long>(pcm.samples + start)));
      for (size_t i = 0; i < 16; ++i) {
        used += static_cast<size_t>(dream_ch32_snprintf(
            line + used, sizeof(line) - used, "%ld%s",
            static_cast<long>(samples[start + i]), i == 15 ? "\n" : ","));
      }
      usb_send_text(line);
      pcm.prefix_sent = true;
      break;
    }
  }
  for (size_t i = 0; i < count; ++i) {
    const uint16_t value = static_cast<uint16_t>(samples[i]);
    const int32_t signed_value = samples[i];
    const uint32_t magnitude = static_cast<uint32_t>(
        signed_value < 0 ? -signed_value : signed_value);
    pcm.nonzero += signed_value != 0;
    if (magnitude > pcm.peak) pcm.peak = magnitude;
    pcm.hash ^= value & 0xffu;
    pcm.hash *= UINT64_C(1099511628211);
    pcm.hash ^= value >> 8;
    pcm.hash *= UINT64_C(1099511628211);
    if (((pcm.samples + i + 1u) & 0x3ffffu) == 0u) {
      char line[80];
      dream_ch32_snprintf(line, sizeof(line),
                          "PCM_CKPT samples=%lu hash=%08lx%08lx\n",
                          static_cast<unsigned long>(pcm.samples + i + 1u),
                          static_cast<unsigned long>(pcm.hash >> 32),
                          static_cast<unsigned long>(pcm.hash));
      usb_send_text(line);
    }
  }
  pcm.samples += static_cast<uint32_t>(count);
  pcm.rate = rate;
  pcm.channels = channels;
  return 0;
}

void status_update(const dream_esp32_status *status, void *) {
  pcm.status = *status;
}

uint64_t trace_fnv_bytes(const uint8_t *data, size_t bytes) {
  uint64_t hash = UINT64_C(1469598103934665603);
  for (size_t i = 0; i < bytes; ++i) {
    hash ^= data[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

}  // namespace

void dream_ch32_fixture_stage(uint32_t stage) { usb_diag[1] = stage; }
uint32_t dream_ch32_fixture_drain_limit(void) { return 32; }
extern "C" void dream_ch32_fixture_au_bytes(
    uint32_t index, const uint8_t *data, uint32_t bytes);
extern "C" bool dream_ch32_fixture_fec_trace_enabled() { return dump_pcm; }
extern "C" void dream_ch32_fixture_fec_trace(const char *line) { usb_send_text(line); }

extern "C" void dream_ch32_fixture_ffmpeg_au_probe(
    uint32_t index, const uint8_t *encoded, uint32_t bytes,
    const int16_t *decoded, uint32_t frames, uint32_t channels,
    int result, int status, uint32_t flags, uint32_t errors) {
  /* IQF2/IQF3 enable diagnostics; normal performance replay avoids the
     per-AU PCM hash and extra USB traffic. */
  if (!dump_pcm) return;
  const uint64_t input_hash = trace_fnv_bytes(encoded, bytes);
  const uint64_t pcm_hash = decoded == nullptr ? UINT64_C(1469598103934665603)
      : trace_fnv_bytes(reinterpret_cast<const uint8_t *>(decoded),
                        size_t(frames) * channels * sizeof(int16_t));
  char line[224];
  dream_ch32_snprintf(line, sizeof(line),
      "FFAU index=%lu bytes=%lu input=%08lx%08lx result=%ld status=%ld "
      "flags=%lu errors=%lu samples=%lu pcm=%08lx%08lx\n",
      static_cast<unsigned long>(index), static_cast<unsigned long>(bytes),
      static_cast<unsigned long>(input_hash >> 32),
      static_cast<unsigned long>(input_hash), static_cast<long>(result),
      static_cast<long>(status), static_cast<unsigned long>(flags),
      static_cast<unsigned long>(errors),
      static_cast<unsigned long>(frames * channels),
      static_cast<unsigned long>(pcm_hash >> 32),
      static_cast<unsigned long>(pcm_hash));
  usb_send_text(line);
  if (result != 0 || index == 338 || index == 351)
    dream_ch32_fixture_au_bytes(index, encoded, bytes);
}
extern "C" void dream_ch32_fixture_au_probe(
    uint32_t index, const uint8_t *encoded, uint32_t bytes,
    const int16_t *decoded, uint32_t samples, uint32_t channels) {
  if (index == 338)
    dream_ch32_fixture_au_bytes(index, encoded, bytes);
  const uint64_t input_hash = trace_fnv_bytes(encoded, bytes);
  const uint64_t pcm_hash = decoded == nullptr ? 0 : trace_fnv_bytes(
      reinterpret_cast<const uint8_t *>(decoded),
      static_cast<size_t>(samples) * sizeof(int16_t));
  char line[160];
  dream_ch32_snprintf(line, sizeof(line),
      "AU_TRACE index=%lu bytes=%lu input=%08lx%08lx samples=%lu "
      "channels=%lu pcm=%08lx%08lx\n",
      static_cast<unsigned long>(index), static_cast<unsigned long>(bytes),
      static_cast<unsigned long>(input_hash >> 32),
      static_cast<unsigned long>(input_hash),
      static_cast<unsigned long>(samples),
      static_cast<unsigned long>(channels),
      static_cast<unsigned long>(pcm_hash >> 32),
      static_cast<unsigned long>(pcm_hash));
  usb_send_text(line);
}
extern "C" void dream_ch32_fixture_au_bytes(
    uint32_t index, const uint8_t *data, uint32_t bytes) {
  char line[1024];
  size_t used = static_cast<size_t>(dream_ch32_snprintf(
      line, sizeof(line), "AU_BYTES index=%lu hex=",
      static_cast<unsigned long>(index)));
  if (used >= sizeof(line) || bytes > (sizeof(line) - used - 2u) / 2u)
    return;
  static const char digits[] = "0123456789abcdef";
  for (uint32_t i = 0; i < bytes; ++i) {
    line[used++] = digits[data[i] >> 4];
    line[used++] = digits[data[i] & 15u];
  }
  line[used++] = '\n';
  line[used] = '\0';
  usb_send_text(line);
}

extern "C" void dream_ch32_allocator_panic_hook(
    size_t request, uintptr_t caller, uint32_t faults) {
  char line[96];
  dream_ch32_snprintf(line, sizeof(line),
      "PANIC heap request=%lu caller=%08lx faults=%08lx\n",
      static_cast<unsigned long>(request), static_cast<unsigned long>(caller),
      static_cast<unsigned long>(faults));
  usb_send_text(line);
}

int main(void) {
  dream_ch32_allocator_init(__dream_heap_start,
      static_cast<size_t>(__dream_heap_end - __dream_heap_start));
  __libc_init_array();
  SystemAndCoreClockUpdate();
  Delay_Init();
  fdk_ch32_allocator_init(__fdk_fast_start,
      static_cast<size_t>(__fdk_fast_end - __fdk_fast_start),
#ifdef DREAM_XHE_CODEC_FFMPEG
      nullptr, 0);
#else
      __fdk_bulk_start,
      static_cast<size_t>(__fdk_bulk_end - __fdk_bulk_start));
#endif

  RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | RCC_HB2Periph_GPIOA, ENABLE);
  RCC_HBPeriphClockCmd(RCC_HBPeriph_DMA1, ENABLE);
  UART_ParaInit(1);
  USBFS_RCC_Init();
  USBFS_Device_Init(ENABLE);

  uint8_t header[12];
  usb_read(header, sizeof(header));
  dump_pcm = memcmp(header, "IQF2", 4) == 0 ||
             memcmp(header, "IQF3", 4) == 0;
  if ((!dump_pcm && memcmp(header, "IQF1", 4) != 0) ||
      le32(header + 8) != 48000 ||
      (le32(header + 4) & 3u) != 0 || le32(header + 4) == 0) {
    usb_send_text("ERROR bad-header\n");
    for (;;) __WFI();
  }
  fixture_bytes = le32(header + 4);
  remaining_bytes = fixture_bytes;
  if (memcmp(header, "IQF3", 4) == 0) {
    uint8_t dump_offset[4];
    usb_read(dump_offset, sizeof(dump_offset));
    pcm_dump_start = le32(dump_offset);
    if (pcm_dump_start > UINT32_MAX - kPcmDumpWindow) {
      usb_send_text("ERROR bad-dump-offset\n");
      for (;;) __WFI();
    }
  }
  pcm.hash = UINT64_C(1469598103934665603);
  usb_diag[0] = 1;
  usb_send_text("ACK1\n");
  usb_diag[0] = 2;
  usb_send_text("START\n");
  usb_diag[0] = 3;
#ifdef DREAM_XHE_CODEC_FFMPEG
  char ddc_line[160];
  dream_ch32_snprintf(ddc_line, sizeof(ddc_line), "%lu/%ld/%08lx",
      4294967295UL, -2147483647L - 1L, 4294967295UL);
  const bool formatter_ok =
      strcmp(ddc_line, "4294967295/-2147483648/ffffffff") == 0;
  usb_send_text(formatter_ok ? "FORMAT_PROBE pass=1\n" : "FORMAT_PROBE pass=0\n");
  const bool zbb_supported = probe_zbb_min_instruction();
  dream_ch32_snprintf(ddc_line, sizeof(ddc_line),
      "ZBB_PROBE supported=%lu trapped=%lu\n",
      static_cast<unsigned long>(zbb_supported ? 1u : 0u),
      static_cast<unsigned long>(usb_zbb_probe_trapped));
  usb_send_text(ddc_line);
  usb_send_text("DDC_BEGIN\n");
  benchmark_ddc();
  dream_ch32_snprintf(ddc_line, sizeof(ddc_line),
      "DDC_BENCH core_hz=%lu blocks=256 cycles_hi=%08lx cycles_lo=%08lx "
      "max_cycles=%lu output_pairs=%lu\n",
      static_cast<unsigned long>(SystemCoreClock),
      static_cast<unsigned long>(ddc_bench_cycles >> 32),
      static_cast<unsigned long>(ddc_bench_cycles),
      static_cast<unsigned long>(ddc_bench_max_cycles),
      static_cast<unsigned long>(ddc_bench_output_pairs));
  usb_send_text(ddc_line);
  const uint32_t arithmetic_cycles = benchmark_core_arithmetic();
  dream_ch32_snprintf(ddc_line, sizeof(ddc_line),
      "CORE_BENCH addi=16000000 loops=1000000 cycles=%lu\n",
      static_cast<unsigned long>(arithmetic_cycles));
  usb_send_text(ddc_line);
  const uint32_t arithmetic_ram_cycles = benchmark_core_arithmetic_ram();
  dream_ch32_snprintf(ddc_line, sizeof(ddc_line),
      "CORE_RAM_BENCH addi=16000000 loops=1000000 cycles=%lu\n",
      static_cast<unsigned long>(arithmetic_ram_cycles));
  usb_send_text(ddc_line);
#endif

  dream_esp32_set_pcm_sink(hash_pcm, nullptr);
  dream_esp32_set_status_sink(status_update, nullptr);
  dream_esp32_report report{};
  const uint64_t wait_before = usb_input_wait_cycles;
  const uint64_t tx_before = usb_output_cycles;
  const uint64_t decode_started = cycle_count64();
  const int result = dream_esp32_decode_live_s16_profile(
      read_iq, nullptr, 48000, DREAM_IQ_INPUT_ZERO_IF, 0, &report);
  const uint64_t elapsed_cycles = cycle_count64() - decode_started;
  const uint64_t input_wait_cycles = usb_input_wait_cycles - wait_before;
  const uint64_t output_cycles = usb_output_cycles - tx_before;
  const uint64_t active_cycles = elapsed_cycles >= input_wait_cycles + output_cycles
      ? elapsed_cycles - input_wait_cycles - output_cycles : 0;
  usb_send_text("DECODE_DONE\n");

  /* The decoder ends at an integral input block; consume any WAV tail so the
     sender never blocks before it can read the result. */
  uint8_t discard[64];
  while (remaining_bytes != 0) {
    const size_t count = remaining_bytes < sizeof(discard)
                             ? remaining_bytes : sizeof(discard);
    usb_read(discard, count);
    remaining_bytes -= static_cast<uint32_t>(count);
  }
  usb_send_text("DRAIN_DONE\n");

  dream_ch32_allocator_stats stats{};
  dream_ch32_allocator_get_stats(&stats);
  const uint32_t dream_integrity = dream_ch32_allocator_validate();
  const uint32_t fdk_integrity = fdk_ch32_allocator_validate();
  char line[384];
#ifdef DREAM_XHE_CODEC_FFMPEG
  dream_ch32_snprintf(line, sizeof(line),
      "PERF core_hz=%lu input_pairs=%lu elapsed_hi=%08lx elapsed_lo=%08lx "
      "wait_hi=%08lx wait_lo=%08lx tx_hi=%08lx tx_lo=%08lx "
      "active_hi=%08lx active_lo=%08lx\n",
      static_cast<unsigned long>(SystemCoreClock),
      static_cast<unsigned long>(report.input_complex_samples),
      static_cast<unsigned long>(elapsed_cycles >> 32),
      static_cast<unsigned long>(elapsed_cycles),
      static_cast<unsigned long>(input_wait_cycles >> 32),
      static_cast<unsigned long>(input_wait_cycles),
      static_cast<unsigned long>(output_cycles >> 32),
      static_cast<unsigned long>(output_cycles),
      static_cast<unsigned long>(active_cycles >> 32),
      static_cast<unsigned long>(active_cycles));
  usb_send_text(line);
  for (unsigned stage = 0; stage < DREAM_PROFILE_STAGE_COUNT; ++stage) {
    dream_profile_stats profile{};
    dream_profile_get_stats(static_cast<dream_esp32_profile_stage>(stage),
                            &profile);
    if (profile.calls == 0)
      continue;
    dream_ch32_snprintf(line, sizeof(line),
        "STAGE id=%lu calls=%lu cycles_hi=%08lx cycles_lo=%08lx "
        "inst_hi=%08lx inst_lo=%08lx max_cycles=%lu\n",
        static_cast<unsigned long>(stage),
        static_cast<unsigned long>(profile.calls),
        static_cast<unsigned long>(profile.cycles >> 32),
        static_cast<unsigned long>(profile.cycles),
        static_cast<unsigned long>(profile.instructions >> 32),
        static_cast<unsigned long>(profile.instructions),
        static_cast<unsigned long>(profile.max_cycles));
    usb_send_text(line);
  }
#ifdef DREAM_CH32_VITERBI_PROFILE
  for (unsigned phase = 0; phase < 7; ++phase) {
    const uint64_t cycles = dream_ch32_viterbi_phase_cycles[phase];
    dream_ch32_snprintf(line, sizeof(line),
        "VITERBI_PHASE id=%lu cycles_hi=%08lx cycles_lo=%08lx\n",
        static_cast<unsigned long>(phase),
        static_cast<unsigned long>(cycles >> 32),
        static_cast<unsigned long>(cycles));
    usb_send_text(line);
  }
  dream_ch32_snprintf(line, sizeof(line),
      "VITERBI_BFLY calls=%lu\n",
      static_cast<unsigned long>(dream_ch32_viterbi_butterfly_calls));
  usb_send_text(line);
#endif
#endif
#ifdef DREAM_XHE_CODEC_FFMPEG
  dream_ch32_snprintf(line, sizeof(line),
      "FFDBG calls=%ld send=%ld/%ld recv=%ld/%ld fmt=%ld/%ld/%ld/%ld "
      "key=%ld limiter=%ld ok=%ld corrupt=%ld early=%ld "
      "open=%ld/%ld au=%ld ptr=%ld\n",
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[0]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[1]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[2]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[3]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[4]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[5]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[10]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[11]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[12]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[6]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[7]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[8]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[9]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[13]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[14]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[15]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[16]),
      static_cast<long>(dream_ch32_ffmpeg_decode_debug[17]));
  usb_send_text(line);
#endif
  dream_ch32_snprintf(line, sizeof(line),
#ifdef DREAM_XHE_CODEC_FFMPEG
      "RESULT backend=ffmpeg result=%ld input_bytes=%lu consumed_bytes=%lu iq_samples=%lu "
#else
      "RESULT backend=fdk result=%ld input_bytes=%lu consumed_bytes=%lu iq_samples=%lu "
#endif
      "pcm_samples=%lu pcm_nonzero=%lu pcm_peak=%lu rate=%lu channels=%lu "
      "hash=%08lx%08lx lock=%u%u%u%u%u audio=%lu/%lu/%lu/%lu "
      "heap_current=%lu heap_peak=%lu heap_largest=%lu "
      "heap_fail=%lu/%lu "
      "integrity=%08lx/%08lx\n",
      static_cast<long>(result), static_cast<unsigned long>(fixture_bytes),
      static_cast<unsigned long>(consumed_bytes),
      static_cast<unsigned long>(report.input_complex_samples),
      static_cast<unsigned long>(pcm.samples),
      static_cast<unsigned long>(pcm.nonzero),
      static_cast<unsigned long>(pcm.peak),
      static_cast<unsigned long>(pcm.rate),
      static_cast<unsigned long>(pcm.channels),
      static_cast<unsigned long>(pcm.hash >> 32),
      static_cast<unsigned long>(pcm.hash),
      pcm.status.acquisition, pcm.status.frame_sync, pcm.status.fac,
      pcm.status.sdc, pcm.status.msc,
      static_cast<unsigned long>(pcm.status.audio_superframes),
      static_cast<unsigned long>(pcm.status.audio_good_superframes),
      static_cast<unsigned long>(pcm.status.audio_access_units),
      static_cast<unsigned long>(pcm.status.audio_correct_access_units),
      static_cast<unsigned long>(stats.primary_current_bytes),
      static_cast<unsigned long>(stats.primary_peak_bytes),
      static_cast<unsigned long>(stats.primary_largest_free_block),
      static_cast<unsigned long>(stats.failed_allocations),
      static_cast<unsigned long>(stats.last_failed_request),
      static_cast<unsigned long>(dream_integrity),
      static_cast<unsigned long>(fdk_integrity));
  usb_send_text(line);
  for (;;) __WFI();
}
