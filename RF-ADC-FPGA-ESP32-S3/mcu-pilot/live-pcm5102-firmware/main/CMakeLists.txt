idf_component_register(
  SRCS
    "app_main.c"
    "spyserver_stream.c"
    "../../pcm5102-firmware/main/pcm5102_output.c"
  INCLUDE_DIRS
    "."
    "../../pcm5102-firmware/main"
  REQUIRES
    dream_rx dream_fixed esp_driver_i2s esp_event esp_hosted esp_netif
    esp_timer esp_wifi heap lwip nvs_flash
)

set(DREAM_LIVE_SIGNAL_RATE "48000" CACHE STRING
  "Live zero-IF IQ rate after SpyServer decimation")
set_property(CACHE DREAM_LIVE_SIGNAL_RATE PROPERTY STRINGS 24000 48000)
set(DREAM_LIVE_IQ_RING_MS "6000" CACHE STRING
  "Live IQ stream-buffer capacity in milliseconds")
set(DREAM_LIVE_PCM_RING_MS "4000" CACHE STRING
  "Decoded PCM stream-buffer capacity in milliseconds")
foreach(ring_ms DREAM_LIVE_IQ_RING_MS DREAM_LIVE_PCM_RING_MS)
  if(NOT "${${ring_ms}}" MATCHES "^[0-9]+$")
    message(FATAL_ERROR "${ring_ms} must be an integer number of milliseconds")
  endif()
endforeach()
set(DREAM_LIVE_SPYSERVER_FREQUENCY "${CONFIG_DREAM_SPYSERVER_FREQUENCY}"
  CACHE STRING "SpyServer IQ center frequency in Hz")
if(NOT DREAM_LIVE_SPYSERVER_FREQUENCY MATCHES "^[0-9]+$")
  message(FATAL_ERROR "DREAM_LIVE_SPYSERVER_FREQUENCY must be an integer in Hz")
endif()
if(DREAM_LIVE_SIGNAL_RATE STREQUAL "24000")
  set(DREAM_LIVE_SPYSERVER_DECIMATION_STAGE 3)
elseif(DREAM_LIVE_SIGNAL_RATE STREQUAL "48000")
  set(DREAM_LIVE_SPYSERVER_DECIMATION_STAGE 2)
else()
  message(FATAL_ERROR "DREAM_LIVE_SIGNAL_RATE must be 24000 or 48000")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_LIVE_SIGNAL_RATE=${DREAM_LIVE_SIGNAL_RATE}
  DREAM_LIVE_IQ_RING_MS=${DREAM_LIVE_IQ_RING_MS}
  DREAM_LIVE_PCM_RING_MS=${DREAM_LIVE_PCM_RING_MS}
  DREAM_LIVE_SPYSERVER_DECIMATION_STAGE=${DREAM_LIVE_SPYSERVER_DECIMATION_STAGE}
  DREAM_LIVE_SPYSERVER_FREQUENCY=${DREAM_LIVE_SPYSERVER_FREQUENCY})
