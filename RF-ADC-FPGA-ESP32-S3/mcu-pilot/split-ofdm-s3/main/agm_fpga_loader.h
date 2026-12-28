#pragma once

#include "esp_err.h"

/* Configure the build-selected AGM AG10K/AG16K passive-serial image.
 * Returns only after nSTATUS and CONF_DONE both prove success. */
esp_err_t agm_fpga_program_at_boot(void);
