#ifndef DREAM_SPLIT_OFDM_WIRE_H
#define DREAM_SPLIT_OFDM_WIRE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
  DREAM_OFDM_WIRE_VERSION = 1,
  DREAM_SPLIT_FORMAT_Q15_OFDM = 1,
  DREAM_SPLIT_FORMAT_F32_EQUALIZED = 2,
  /* Verification-only tap immediately before the normalized OFDM FFT. */
  DREAM_SPLIT_FORMAT_Q15_PREFFT = 3,
  /* Signed complex coefficients in Q4.12, used by FPGA oracle/control data. */
  DREAM_SPLIT_FORMAT_Q12_COMPLEX = 4,
  /* Exact host oracle for adaptive complex coefficients. */
  DREAM_SPLIT_FORMAT_F32_COMPLEX = 5,
  DREAM_OFDM_HEADER_BYTES = 32,
  DREAM_OFDM_MAX_CARRIERS = 2048,
  DREAM_EQUALIZED_CELL_BYTES = 12,
  DREAM_OFDM_DEFAULT_PORT = 7373,
  /* FPGA-master physical link: 16-byte header, Q8.8 I/Q/reliability cells,
     then a big-endian CRC-16/CCITT-FALSE over header plus payload. */
  DREAM_FPGA_EQ_HEADER_BYTES = 16,
  DREAM_FPGA_EQ_VERSION = 1,
  DREAM_FPGA_EQ_FORMAT_Q8 = 1,
  DREAM_FPGA_EQ_CELL_BYTES = 6,
  DREAM_FPGA_EQ_TRAILER_BYTES = 2,
  DREAM_FPGA_EQ_MAX_CELLS = 511,
  DREAM_FPGA_EQ_MAX_FRAME_BYTES =
      DREAM_FPGA_EQ_HEADER_BYTES +
      DREAM_FPGA_EQ_MAX_CELLS * DREAM_FPGA_EQ_CELL_BYTES +
      DREAM_FPGA_EQ_TRAILER_BYTES,
  DREAM_FPGA_FFT_HEADER_BYTES = 16,
  DREAM_FPGA_FFT_CELL_BYTES = 4,
  DREAM_FPGA_FFT_TRAILER_BYTES = 2,
  DREAM_FPGA_FFT_MAX_CARRIERS = 511,
  DREAM_FPGA_FFT_MAX_FRAME_BYTES =
      DREAM_FPGA_FFT_HEADER_BYTES +
      DREAM_FPGA_FFT_MAX_CARRIERS * DREAM_FPGA_FFT_CELL_BYTES +
      DREAM_FPGA_FFT_TRAILER_BYTES,
};

static const uint8_t DREAM_OFDM_MAGIC[4] = {'D', 'O', 'F', 'M'};
static const uint8_t DREAM_FPGA_EQ_MAGIC[4] = {'D', 'E', 'Q', '1'};
static const uint8_t DREAM_FPGA_FFT_MAGIC[4] = {'D', 'F', 'T', '1'};

static inline uint16_t dream_ofdm_get_u16(const uint8_t *p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t dream_ofdm_get_u32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

static inline void dream_ofdm_put_u16(uint8_t *p, uint16_t value) {
  p[0] = (uint8_t)(value >> 8);
  p[1] = (uint8_t)value;
}

static inline void dream_ofdm_put_u32(uint8_t *p, uint32_t value) {
  p[0] = (uint8_t)(value >> 24);
  p[1] = (uint8_t)(value >> 16);
  p[2] = (uint8_t)(value >> 8);
  p[3] = (uint8_t)value;
}

/* Payloads use network byte order too.  memcpy keeps these helpers valid in C
   and C++ without aliasing or alignment assumptions. */
static inline float dream_ofdm_get_f32(const uint8_t *p) {
  const uint32_t bits = dream_ofdm_get_u32(p);
  float value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static inline void dream_ofdm_put_f32(uint8_t *p, float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  dream_ofdm_put_u32(p, bits);
}

/* Small table-free CRC: frames are under 9 KiB and arrive only at the DRM
   OFDM symbol rate, so this costs negligible CPU on both endpoints. */
static inline uint32_t dream_ofdm_crc32(const uint8_t *data, size_t size) {
  uint32_t crc = UINT32_C(0xffffffff);
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (uint32_t)-(int32_t)(crc & 1));
  }
  return ~crc;
}

static inline uint16_t dream_fpga_crc16_update(uint16_t crc, uint8_t byte) {
  crc ^= (uint16_t)byte << 8;
  for (unsigned bit = 0; bit < 8; ++bit)
    crc = (uint16_t)((crc << 1) ^ ((crc & UINT16_C(0x8000))
                                      ? UINT16_C(0x1021) : 0));
  return crc;
}

static inline uint16_t dream_fpga_crc16(const uint8_t *data, size_t size) {
  uint16_t crc = UINT16_C(0xffff);
  for (size_t i = 0; i < size; ++i)
    crc = dream_fpga_crc16_update(crc, data[i]);
  return crc;
}

typedef struct {
  uint32_t sequence;
  uint16_t cell_count;
  int16_t symbol_id;
  uint8_t robustness_mode;
  uint8_t spectrum_occupancy;
} dream_fpga_eq_header;

typedef struct {
  uint32_t sequence;
  uint16_t carrier_count;
  int16_t time_correction;
  uint8_t robustness_mode;
  uint8_t spectrum_occupancy;
} dream_fpga_fft_header;

/* Portable parser shared by the physical S3 source and the Verilator wire
   gate. It deliberately validates the complete transaction before exposing
   any payload pointer to the decoder. */
static inline int dream_fpga_eq_parse(const uint8_t *data, size_t bytes,
                                      size_t cell_capacity,
                                      dream_fpga_eq_header *header) {
  if (data == NULL || header == NULL ||
      bytes < DREAM_FPGA_EQ_HEADER_BYTES + DREAM_FPGA_EQ_TRAILER_BYTES ||
      memcmp(data, DREAM_FPGA_EQ_MAGIC, sizeof(DREAM_FPGA_EQ_MAGIC)) != 0 ||
      data[4] != DREAM_FPGA_EQ_VERSION ||
      data[7] != DREAM_FPGA_EQ_FORMAT_Q8)
    return -1;
  const uint16_t count = dream_ofdm_get_u16(data + 12);
  const size_t wanted = DREAM_FPGA_EQ_HEADER_BYTES +
      (size_t)count * DREAM_FPGA_EQ_CELL_BYTES + DREAM_FPGA_EQ_TRAILER_BYTES;
  if (count == 0 || count > DREAM_FPGA_EQ_MAX_CELLS ||
      count > cell_capacity || bytes != wanted)
    return -2;
  if (dream_ofdm_get_u16(data + bytes - 2) !=
      dream_fpga_crc16(data, bytes - 2))
    return -3;
  header->sequence = dream_ofdm_get_u32(data + 8);
  header->cell_count = count;
  header->symbol_id = (int16_t)dream_ofdm_get_u16(data + 14);
  header->robustness_mode = data[5];
  header->spectrum_occupancy = data[6];
  return 0;
}

static inline int dream_fpga_fft_parse(const uint8_t *data, size_t bytes,
                                       size_t carrier_capacity,
                                       dream_fpga_fft_header *header) {
  if (data == NULL || header == NULL ||
      bytes < DREAM_FPGA_FFT_HEADER_BYTES + DREAM_FPGA_FFT_TRAILER_BYTES ||
      memcmp(data, DREAM_FPGA_FFT_MAGIC, sizeof(DREAM_FPGA_FFT_MAGIC)) != 0 ||
      data[4] != DREAM_FPGA_EQ_VERSION || data[7] != 1)
    return -1;
  const uint16_t count = dream_ofdm_get_u16(data + 12);
  const size_t wanted = DREAM_FPGA_FFT_HEADER_BYTES +
      (size_t)count * DREAM_FPGA_FFT_CELL_BYTES + DREAM_FPGA_FFT_TRAILER_BYTES;
  if (count == 0 || count > DREAM_FPGA_FFT_MAX_CARRIERS ||
      count > carrier_capacity || bytes != wanted)
    return -2;
  if (dream_ofdm_get_u16(data + bytes - 2) !=
      dream_fpga_crc16(data, bytes - 2))
    return -3;
  header->sequence = dream_ofdm_get_u32(data + 8);
  header->carrier_count = count;
  header->time_correction = (int16_t)dream_ofdm_get_u16(data + 14);
  header->robustness_mode = data[5];
  header->spectrum_occupancy = data[6];
  return 0;
}

#endif
