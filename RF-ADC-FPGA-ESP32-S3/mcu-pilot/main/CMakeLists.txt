set(DREAM_SIGNAL_RATE "48000" CACHE STRING "Embedded IQ signal rate")
set_property(CACHE DREAM_SIGNAL_RATE PROPERTY STRINGS 24000 48000)
if(DREAM_SIGNAL_RATE STREQUAL "24000")
  set(IQ_FIXTURE "${CMAKE_CURRENT_LIST_DIR}/../assets/spyserver_778k_24k.cs8")
  set(IQ_FIXTURE_DEFINE DREAM_IQ_FIXTURE_24K=1)
elseif(DREAM_SIGNAL_RATE STREQUAL "48000")
  set(IQ_FIXTURE "${CMAKE_CURRENT_LIST_DIR}/../assets/spyserver_778k_48k.cs8")
  set(IQ_FIXTURE_DEFINE DREAM_IQ_FIXTURE_24K=0)
else()
  message(FATAL_ERROR "DREAM_SIGNAL_RATE must be 24000 or 48000")
endif()
if(NOT EXISTS "${IQ_FIXTURE}")
  message(FATAL_ERROR
    "Missing IQ fixture. Run tools/prepare_spyserver_fixture.py --output-rate ${DREAM_SIGNAL_RATE}")
endif()
idf_component_register(
  SRCS "app_main.c"
  INCLUDE_DIRS "."
  REQUIRES dream_fixed dream_portable dream_rx esp_timer esp_psram heap
  EMBED_FILES "${IQ_FIXTURE}"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_SIGNAL_RATE=${DREAM_SIGNAL_RATE} ${IQ_FIXTURE_DEFINE})
if(DREAM_FIXED_OFDM)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_OFDM=1)
else()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_OFDM=0)
endif()
