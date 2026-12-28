#ifndef DREAM_CH32_USB_CONSOLE_H
#define DREAM_CH32_USB_CONSOLE_H

#include <stdint.h>

// Accept a control byte only immediately after '~', including across packets.
inline bool dream_ch32_usb_console_command(uint8_t byte, bool &prefix) {
  if (byte == '~') {
    prefix = true;
    return false;
  }
  const bool accepted = prefix;
  prefix = false;
  return accepted;
}

inline char dream_ch32_usb_receive_status(uint8_t status, char letter) {
  // ETypeRxStatus: 0 absent, 1 CRC error, 2 data error, 3 RX_OK.
  return status == 3 ? letter : (status ? '?' : '-');
}

#endif
