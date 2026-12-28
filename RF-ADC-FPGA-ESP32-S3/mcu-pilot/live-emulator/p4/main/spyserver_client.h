#pragma once

#include <stdint.h>

typedef struct {
  uint64_t complex_samples;
  uint64_t iq_energy;
  uint32_t messages;
  uint32_t dropped_messages;
  uint32_t first_sequence;
  uint32_t last_sequence;
} spy_capture_report;

int spyserver_capture(const char *host, uint16_t port, uint32_t frequency_hz,
                      uint32_t gain, uint64_t requested_complex_samples,
                      spy_capture_report *report);

