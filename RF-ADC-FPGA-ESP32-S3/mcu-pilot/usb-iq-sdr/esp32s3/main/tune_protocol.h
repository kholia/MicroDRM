#pragma once

#include <stddef.h>
#include <stdint.h>

#define DREAM_TUNE_FRAME_SIZE 9
#define DREAM_TUNE_ADC_HZ UINT32_C(30000000)
#define DREAM_TUNE_DEFAULT_HZ UINT32_C(792000)
#define DREAM_TUNE_MIN_HZ UINT32_C(1000)
#define DREAM_TUNE_MAX_HZ UINT32_C(14999000)

uint8_t dream_tune_crc8(uint8_t crc, uint8_t value);
uint32_t dream_tune_phase_word(uint32_t frequency_hz, uint32_t adc_hz);
void dream_tune_build_frame(uint8_t frame[DREAM_TUNE_FRAME_SIZE],
                            uint8_t sequence, uint32_t phase_word);

