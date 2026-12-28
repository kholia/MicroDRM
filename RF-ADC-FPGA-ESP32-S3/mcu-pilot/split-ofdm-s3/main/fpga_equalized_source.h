#ifndef DREAM_FPGA_EQUALIZED_SOURCE_H
#define DREAM_FPGA_EQUALIZED_SOURCE_H

#include "dream_esp32.h"

int fpga_equalized_source_init(void);
int fpga_equalized_source(dream_esp32_equalized_cell *cells,
                          size_t cell_capacity,
                          dream_esp32_equalized_frame *frame,
                          void *context);

#endif
