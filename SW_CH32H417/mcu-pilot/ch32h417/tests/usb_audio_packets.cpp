// Feed the host parser packets encoded by the actual firmware implementation.
#include "dream_ch32_usb_audio.h"
#include "dream_ch32_usb_console.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main(int argc, char **) {
  bool prefix = false;
  const char echoed[] = "EVENT decoder_started backend=ffmpeg v3fddc\r\n"
                        "DRM seq=123 boot=0 fault=0x00000000 lock=AFCSM\r\n";
  for (char byte : echoed)
    assert(!dream_ch32_usb_console_command(uint8_t(byte), prefix));
  for (char control : {'a', 'A', 'c', 'C', 'n', 'w', 's', '?', 'b', 'h', '0'}) {
    assert(!dream_ch32_usb_console_command('~', prefix));
    assert(dream_ch32_usb_console_command(uint8_t(control), prefix));
    assert(!dream_ch32_usb_console_command(uint8_t(control), prefix));
  }
  // Disconnection drops an incomplete prefix before the next host connects.
  assert(!dream_ch32_usb_console_command('~', prefix));
  prefix = false;
  assert(!dream_ch32_usb_console_command('c', prefix));
  assert(dream_ch32_usb_receive_status(0, 'F') == '-');
  assert(dream_ch32_usb_receive_status(1, 'C') == '?');
  assert(dream_ch32_usb_receive_status(2, 'F') == '?');
  assert(dream_ch32_usb_receive_status(3, 'F') == 'F');
  const uint32_t rate = argc > 1 ? 48000 : 32000;
  uint8_t packet[kUsbAudioPacket];
  const int16_t samples[] = {32767, -32768, 0, 42, -1, 1234};
  auto emit = [&](const int16_t *data, uint32_t count, uint32_t sequence,
                  uint32_t position, uint32_t flags) {
    const size_t bytes = usb_audio_packet(packet, data, count, sequence,
                                         position, flags, rate);
    std::fwrite(packet, 1, bytes, stdout);
  };
  if (argc > 2) {
    int16_t mono[kUsbAudioMonoFrames];
    for (size_t i = 0; i < kUsbAudioMonoFrames; ++i)
      mono[i] = int16_t(-32768 + 257 * int(i));
    emit(nullptr, 0, 0, 0, 1);
    emit(mono, kUsbAudioMonoFrames, 1, 0, kUsbAudioMono);
    emit(nullptr, 0, 2, kUsbAudioMonoFrames, 2);
    return 0;
  }
  std::puts("EVENT usb_ready");
  emit(nullptr, 0, 0, 0, 1);
  emit(samples, 3, 1, 0, 0);
  std::puts("DRM fault=0x00000000");
  emit(samples, 3, 2, 5, 0);
  emit(nullptr, 5, 3, 10, 4);
  emit(nullptr, 0, 4, 15, 2);
}
