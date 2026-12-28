#ifndef DREAM_FPGA_OFDM_SOURCE_H
#define DREAM_FPGA_OFDM_SOURCE_H

#include "dream_esp32.h"

int fpga_ofdm_source_init(void);
int fpga_ofdm_source(int16_t *interleaved_carriers,
                     size_t carrier_capacity,
                     dream_esp32_ofdm_frame *frame,
                     void *context);

#endif
