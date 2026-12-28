#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "tune_protocol.h"

int main(void)
{
    if (dream_tune_phase_word(792000, DREAM_TUNE_ADC_HZ) != 113387137u)
        return 1;
    if (dream_tune_phase_word(778000, DREAM_TUNE_ADC_HZ) != 111382819u)
        return 2;
    if (dream_tune_phase_word(1278000, DREAM_TUNE_ADC_HZ) != 182965607u)
        return 3;
    uint8_t first[DREAM_TUNE_FRAME_SIZE];
    uint8_t second[DREAM_TUNE_FRAME_SIZE];
    dream_tune_build_frame(first, 7, 111382819u);
    dream_tune_build_frame(second, 7, 111382819u);
    if (memcmp(first, second, sizeof(first)) != 0 || first[0] != 0xA5 ||
        first[1] != 0x5A || first[2] != 0x01)
        return 4;
    uint8_t crc = 0;
    for (size_t i = 2; i < sizeof(first) - 1; ++i)
        crc = dream_tune_crc8(crc, first[i]);
    if (crc != first[8]) return 5;
    printf("tune-protocol 778k=%u 792k=%u 1278k=%u crc=%02x verdict=PASS\n",
           dream_tune_phase_word(778000, DREAM_TUNE_ADC_HZ),
           dream_tune_phase_word(792000, DREAM_TUNE_ADC_HZ),
           dream_tune_phase_word(1278000, DREAM_TUNE_ADC_HZ), first[8]);
    return 0;
}
