#include "tune_protocol.h"

uint8_t dream_tune_crc8(uint8_t crc, uint8_t value)
{
    for (int bit = 7; bit >= 0; --bit) {
        const uint8_t feedback = ((crc >> 7) ^ (value >> bit)) & 1;
        crc <<= 1;
        if (feedback) crc ^= 0x07;
    }
    return crc;
}

uint32_t dream_tune_phase_word(uint32_t frequency_hz, uint32_t adc_hz)
{
    const uint64_t numerator = ((uint64_t)frequency_hz << 32) + adc_hz / 2;
    return (uint32_t)(numerator / adc_hz);
}

void dream_tune_build_frame(uint8_t frame[DREAM_TUNE_FRAME_SIZE],
                            uint8_t sequence, uint32_t phase_word)
{
    frame[0] = 0xA5;
    frame[1] = 0x5A;
    frame[2] = 0x01;
    frame[3] = sequence;
    frame[4] = (uint8_t)phase_word;
    frame[5] = (uint8_t)(phase_word >> 8);
    frame[6] = (uint8_t)(phase_word >> 16);
    frame[7] = (uint8_t)(phase_word >> 24);
    uint8_t crc = 0;
    for (size_t i = 2; i < DREAM_TUNE_FRAME_SIZE - 1; ++i)
        crc = dream_tune_crc8(crc, frame[i]);
    frame[8] = crc;
}

