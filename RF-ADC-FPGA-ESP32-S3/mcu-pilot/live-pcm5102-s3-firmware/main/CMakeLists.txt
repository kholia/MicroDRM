set(P4_LIVE_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../live-pcm5102-firmware/main")
set(PCM5102_MAIN "${CMAKE_CURRENT_LIST_DIR}/../../pcm5102-firmware/main")

set(MAIN_SRCS "${P4_LIVE_MAIN}/app_main.c" "${PCM5102_MAIN}/pcm5102_output.c")
set(MAIN_INCLUDES "${P4_LIVE_MAIN}" "${PCM5102_MAIN}")
set(MAIN_REQUIRES dream_rx dream_fixed esp_driver_i2s esp_timer heap)
set(DREAM_LIVE_SPI_IQ "$ENV{DREAM_LIVE_SPI_IQ}")
if(DREAM_LIVE_SPI_IQ)
  list(APPEND MAIN_SRCS ms9280_stream.c)
  list(APPEND MAIN_INCLUDES "." "../../../ms9280-2k-probe/s3-link/main")
  list(APPEND MAIN_REQUIRES esp_driver_gpio esp_driver_spi)
else()
  list(APPEND MAIN_SRCS "${P4_LIVE_MAIN}/spyserver_stream.c")
  list(APPEND MAIN_REQUIRES esp_event esp_netif esp_wifi lwip nvs_flash)
endif()
idf_component_register(SRCS ${MAIN_SRCS} INCLUDE_DIRS ${MAIN_INCLUDES}
                       REQUIRES ${MAIN_REQUIRES})

set(DREAM_LIVE_SIGNAL_RATE "24000" CACHE STRING
  "Live complex IQ sample rate")
set_property(CACHE DREAM_LIVE_SIGNAL_RATE PROPERTY STRINGS 24000 48000)
set(DREAM_LIVE_IQ_RING_MS "1500" CACHE STRING
  "Live IQ stream-buffer capacity in milliseconds")
set(DREAM_LIVE_PCM_RING_MS "1500" CACHE STRING
  "Decoded PCM stream-buffer capacity in milliseconds")
set(DREAM_LIVE_SPYSERVER_FREQUENCY "${CONFIG_DREAM_SPYSERVER_FREQUENCY}"
  CACHE STRING "SpyServer IQ center frequency in Hz")
foreach(integer_setting DREAM_LIVE_SIGNAL_RATE DREAM_LIVE_IQ_RING_MS
                        DREAM_LIVE_PCM_RING_MS DREAM_LIVE_SPYSERVER_FREQUENCY)
  if(NOT "${${integer_setting}}" MATCHES "^[0-9]+$")
    message(FATAL_ERROR "${integer_setting} must be an integer")
  endif()
endforeach()
if(DREAM_LIVE_SIGNAL_RATE STREQUAL "24000")
  set(DREAM_LIVE_SPYSERVER_DECIMATION_STAGE 3)
elseif(DREAM_LIVE_SIGNAL_RATE STREQUAL "48000")
  set(DREAM_LIVE_SPYSERVER_DECIMATION_STAGE 2)
else()
  message(FATAL_ERROR "DREAM_LIVE_SIGNAL_RATE must be 24000 or 48000")
endif()

target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_NATIVE_WIFI=1
  DREAM_LIVE_SIGNAL_RATE=${DREAM_LIVE_SIGNAL_RATE}
  DREAM_LIVE_IQ_RING_MS=${DREAM_LIVE_IQ_RING_MS}
  DREAM_LIVE_PCM_RING_MS=${DREAM_LIVE_PCM_RING_MS}
  DREAM_LIVE_SPYSERVER_DECIMATION_STAGE=${DREAM_LIVE_SPYSERVER_DECIMATION_STAGE}
  DREAM_LIVE_SPYSERVER_FREQUENCY=${DREAM_LIVE_SPYSERVER_FREQUENCY})

if(DREAM_LIVE_SPI_IQ)
  if(NOT DREAM_LIVE_SIGNAL_RATE STREQUAL "48000")
    message(FATAL_ERROR "MS9280 SPI delivers 48000 complex samples per second")
  endif()
  set(SPI_GPIO 8 9 10 11 12)
  foreach(dac_gpio CONFIG_DREAM_PCM5102_BCLK_GPIO CONFIG_DREAM_PCM5102_WS_GPIO
                   CONFIG_DREAM_PCM5102_DOUT_GPIO)
    if("${${dac_gpio}}" IN_LIST SPI_GPIO)
      message(FATAL_ERROR "${dac_gpio} conflicts with the MS9280 SPI link")
    endif()
  endforeach()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_LIVE_SPI_IQ=1)
endif()
