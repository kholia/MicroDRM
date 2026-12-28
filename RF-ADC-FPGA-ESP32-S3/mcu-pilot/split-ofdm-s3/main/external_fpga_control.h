#pragma once

#include "esp_err.h"

/* Hold the external FPGA DSP in reset, verify its PLL status, then release it. */
esp_err_t external_fpga_prepare(void);
