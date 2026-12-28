cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../components")
set(DREAM_XHE_CODEC "fdk" CACHE STRING
  "xHE-AAC decoder backend: libxaac or fdk")
set(DREAM_AGM_FPGA_BOOT OFF CACHE BOOL
  "Configure an external AGM AG10K/AG16K over passive serial at boot")
set(DREAM_EXTERNAL_FPGA_CONFIGURED OFF CACHE BOOL
  "Use an FPGA configured independently (for example Cyclone IV over JTAG)")
set(DREAM_FPGA_EQUALIZED_SOURCE OFF CACHE BOOL
  "Receive fixed-point equalized symbols from the configured FPGA over SPI")
set(DREAM_FPGA_OFDM_SOURCE OFF CACHE BOOL
  "Receive fixed-point FFT carriers from the configured FPGA over SPI")
set(DREAM_AGM_FPGA_RBF
  "${CMAKE_CURRENT_LIST_DIR}/../fpga-ms9280-front-end/build/mode-a-fft-production-ag16k/ms9280_mode_a_fft_ag16k_slave.rbf"
  CACHE FILEPATH "Supra passive-serial RBF embedded in the S3 application")
set(DREAM_AGM_FPGA_NCONFIG_GPIO 38 CACHE STRING "S3 GPIO -> AGM nCONFIG")
set(DREAM_AGM_FPGA_NSTATUS_GPIO 39 CACHE STRING "S3 GPIO <- AGM nSTATUS")
set(DREAM_AGM_FPGA_CONF_DONE_GPIO 40 CACHE STRING "S3 GPIO <- AGM CONF_DONE")
set(DREAM_AGM_FPGA_DCLK_GPIO 41 CACHE STRING "S3 GPIO -> AGM DCLK")
set(DREAM_AGM_FPGA_DATA0_GPIO 42 CACHE STRING "S3 GPIO -> AGM DATA0")
set(DREAM_AGM_FPGA_SPI_CS_GPIO 9 CACHE STRING "AGM FPGA -> S3 SPI CS")
set(DREAM_EXTERNAL_FPGA_RESET_GPIO -1 CACHE STRING
  "S3 open-drain reset output for an independently configured FPGA")
set(DREAM_EXTERNAL_FPGA_LOCK_GPIO -1 CACHE STRING
  "S3 lock/status input from an independently configured FPGA")
set(DREAM_AGM_FPGA_CLOCK_HZ 2000000 CACHE STRING
  "AGM passive-serial DCLK rate")
if(DREAM_XHE_CODEC STREQUAL "fdk")
  set(COMPONENTS main fdk_aac_port)
else()
  set(COMPONENTS main libxaac_port)
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(dream_split_ofdm_s3)
