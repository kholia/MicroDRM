#ifndef DREAM_CH32_USB_AUDIO_H
#define DREAM_CH32_USB_AUDIO_H
#include <stddef.h>
#include <stdint.h>

/* CH32AU01, then six little-endian u32s: sequence, stereo-frame position,
   frame count, sample rate, flags (1=start, 2=end, 4=silence, 8=mono), payload CRC-32.
   Silence runs carry their frame count with an empty payload, losslessly. */
constexpr size_t kUsbAudioHeader = 32;
constexpr size_t kUsbAudioFrames = 128;
constexpr size_t kUsbAudioMonoFrames = 2 * kUsbAudioFrames;
constexpr uint32_t kUsbAudioMono = 8;
constexpr size_t kUsbAudioPacket = kUsbAudioHeader + 4 * kUsbAudioFrames;
inline void usb_audio_u32(uint8_t *out, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) out[i] = uint8_t(value >> (8 * i));
}
inline size_t usb_audio_packet(uint8_t *out, const int16_t *samples,
                              uint32_t frames, uint32_t sequence,
                              uint32_t position, uint32_t flags,
                              uint32_t rate, bool mono = false) {
  const char magic[] = "CH32AU01";
  for (unsigned i = 0; i < 8; ++i) out[i] = magic[i];
  usb_audio_u32(out + 8, sequence);
  usb_audio_u32(out + 12, position);
  usb_audio_u32(out + 16, frames);
  usb_audio_u32(out + 20, rate);
  usb_audio_u32(out + 24, flags);
  const uint32_t payload_frames = flags == 4 ? 0 : frames;
  uint32_t crc = UINT32_MAX;
  const bool packed = flags == kUsbAudioMono;
  const size_t input_stride = packed || mono ? 1 : 2;
  const size_t payload_bytes = payload_frames * (packed ? 2u : 4u);
  uint8_t *payload = out + kUsbAudioHeader;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  // Mono packets and interleaved stereo already have the wire byte order.
  if (payload_bytes != 0 && (packed || !mono)) {
    __builtin_memcpy(payload, samples, payload_bytes);
  } else
#endif
  if (packed) {
    for (size_t i = 0; i < payload_frames; ++i) {
      const uint16_t sample = uint16_t(samples[i]);
      payload[2 * i] = uint8_t(sample);
      payload[2 * i + 1] = uint8_t(sample >> 8);
    }
  } else {
    for (size_t i = 0; i < payload_frames; ++i) {
      const uint16_t left = uint16_t(samples[input_stride * i]);
      const uint16_t right = uint16_t(samples[input_stride * i + input_stride - 1]);
      payload[4 * i] = uint8_t(left);
      payload[4 * i + 1] = uint8_t(left >> 8);
      payload[4 * i + 2] = uint8_t(right);
      payload[4 * i + 3] = uint8_t(right >> 8);
    }
  }
  /* Reflected IEEE CRC-32, four input bits per lookup. */
  static constexpr uint32_t crc_nibble[16]
#ifdef DREAM_CH32_USB_ITCM
      __attribute__((section(".load.usb.crc")))
#endif
      = {
      0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
      0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
      0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
      0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu,
  };
  for (size_t i = 0; i < payload_bytes; ++i) {
    crc ^= payload[i];
    crc = (crc >> 4) ^ crc_nibble[crc & 15u];
    crc = (crc >> 4) ^ crc_nibble[crc & 15u];
  }
  usb_audio_u32(out + 28, ~crc);
  return kUsbAudioHeader + payload_bytes;
}
#endif
