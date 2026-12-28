#ifndef DREAM_LIVE_SPYSERVER_PROTOCOL_H
#define DREAM_LIVE_SPYSERVER_PROTOCOL_H

#include <stdint.h>

enum {
  SPYSERVER_PROTOCOL_VERSION = 0x020006a4,
  SPYSERVER_MAX_MESSAGE_BODY_SIZE = 1024 * 1024,
  SPY_CMD_HELLO = 0,
  SPY_CMD_SET_SETTING = 2,
  SPY_MSG_DEVICE_INFO = 0,
  SPY_MSG_CLIENT_SYNC = 1,
  SPY_MSG_INT16_IQ = 101,
  SPY_SETTING_STREAMING_MODE = 0,
  SPY_SETTING_STREAMING_ENABLED = 1,
  SPY_SETTING_GAIN = 2,
  SPY_SETTING_IQ_FORMAT = 100,
  SPY_SETTING_IQ_FREQUENCY = 101,
  SPY_SETTING_IQ_DECIMATION = 102,
  SPY_SETTING_IQ_DIGITAL_GAIN = 103,
  SPY_STREAM_TYPE_IQ = 1,
  SPY_STREAM_FORMAT_INT16 = 2,
};

typedef struct __attribute__((packed)) {
  uint32_t command_type;
  uint32_t body_size;
} spy_command_header;

typedef struct __attribute__((packed)) {
  uint32_t protocol_id;
  uint32_t message_type;
  uint32_t stream_type;
  uint32_t sequence_number;
  uint32_t body_size;
} spy_message_header;

typedef struct __attribute__((packed)) {
  uint32_t device_type;
  uint32_t device_serial;
  uint32_t maximum_sample_rate;
  uint32_t maximum_bandwidth;
  uint32_t decimation_stage_count;
  uint32_t gain_stage_count;
  uint32_t maximum_gain_index;
  uint32_t minimum_frequency;
  uint32_t maximum_frequency;
  uint32_t resolution;
  uint32_t minimum_iq_decimation;
  uint32_t forced_iq_format;
} spy_device_info;

typedef struct __attribute__((packed)) {
  uint32_t can_control;
  uint32_t gain;
  uint32_t device_center_frequency;
  uint32_t iq_center_frequency;
  uint32_t fft_center_frequency;
  uint32_t minimum_iq_center_frequency;
  uint32_t maximum_iq_center_frequency;
  uint32_t minimum_fft_center_frequency;
  uint32_t maximum_fft_center_frequency;
} spy_client_sync;

#endif
