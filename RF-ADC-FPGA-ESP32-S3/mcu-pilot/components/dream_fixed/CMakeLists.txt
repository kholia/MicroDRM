idf_component_register(
  SRCS "dream_fixed.c"
  INCLUDE_DIRS "include"
  REQUIRES esp-dsp esp_system freertos log
)

option(DREAM_FIXED_P4_FFT_REV1_REPAIR
  "Qualify and repair the ESP-DSP Q15 ARP4 FFT tail on ESP32-P4 rev 1.3" OFF)

target_compile_options(${COMPONENT_LIB} PRIVATE
  -O3 -ffunction-sections -fdata-sections -Wall -Wextra)

# esp-emu v0.40.1 models the P4 scalar ISA but not its PIE vector extension.
# Production P4 builds keep ESP-DSP's _arp4 assembly; the emulator profile
# explicitly calls the same library's ANSI reference kernel.
if(DREAM_FIXED_EMULATOR_ANSI)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_FORCE_ANSI=1)
endif()
if(DREAM_FIXED_P4_FFT_REV1_REPAIR)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_FIXED_P4_FFT_REV1_REPAIR=1)
endif()
