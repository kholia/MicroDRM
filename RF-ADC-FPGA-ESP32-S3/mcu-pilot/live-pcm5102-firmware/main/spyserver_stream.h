#ifndef DREAM_LIVE_SPYSERVER_STREAM_H
#define DREAM_LIVE_SPYSERVER_STREAM_H

#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

typedef struct {
  uint64_t input_complex_samples;
  uint64_t output_complex_samples;
  uint64_t reconnects;
  uint32_t messages;
  uint32_t dropped_messages;
  uint32_t saturated_samples;
} spyserver_stream_report;

typedef struct {
  uint32_t requested_frequency_hz;
  uint32_t active_frequency_hz;
  uint32_t minimum_frequency_hz;
  uint32_t maximum_frequency_hz;
} spyserver_frequency_status;

/* Reconnect forever and place zero-IF DREAM_LIVE_SIGNAL_RATE interleaved S16
   IQ in output. Intended to run in its own FreeRTOS task. */
void spyserver_stream_forever(StreamBufferHandle_t output,
                              spyserver_stream_report *report);

/* Request a new raw SpyServer IQ center frequency. The stream task applies
   it at the next message boundary so command frames cannot be interleaved. */
int spyserver_request_frequency(uint32_t frequency_hz);
void spyserver_get_frequency_status(spyserver_frequency_status *status);

#endif
