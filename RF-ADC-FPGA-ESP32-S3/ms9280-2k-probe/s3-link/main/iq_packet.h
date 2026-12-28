#ifndef MS9280_IQ_PACKET_H
#define MS9280_IQ_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    IQ_PAIRS = 32,
    IQ_HEADER_BYTES = 8,
    IQ_PACKET_BYTES = IQ_HEADER_BYTES + 4 * IQ_PAIRS
};

struct iq_packet {
    uint32_t sequence;
    bool overrange;
    int16_t samples[2 * IQ_PAIRS];
};

static inline int16_t iq_read_s16(const uint8_t *data)
{
    int32_t value = ((int32_t)data[0] << 8) | data[1];
    return (int16_t)(value < 0x8000 ? value : value - 0x10000);
}

static inline bool iq_packet_parse(const uint8_t *data, size_t length,
                                   struct iq_packet *packet)
{
    if (length != IQ_PACKET_BYTES || data[0] != 'I' || data[1] != 'Q' ||
        data[2] != IQ_PAIRS || (data[3] & 0xfe) != 0)
        return false;

    packet->overrange = (data[3] & 1) != 0;
    packet->sequence = ((uint32_t)data[4] << 24) | ((uint32_t)data[5] << 16) |
                       ((uint32_t)data[6] << 8) | data[7];
    for (unsigned i = 0; i < 2 * IQ_PAIRS; ++i)
        packet->samples[i] = iq_read_s16(data + IQ_HEADER_BYTES + 2 * i);
    return true;
}

#endif
