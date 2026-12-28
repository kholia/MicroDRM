set(IQ_FIXTURE "${CMAKE_CURRENT_LIST_DIR}/../../assets/spyserver_778k_48k.cs8")
if(NOT EXISTS "${IQ_FIXTURE}")
  message(FATAL_ERROR
    "Missing IQ fixture. Run mcu-pilot/tools/prepare_spyserver_fixture.py first")
endif()

idf_component_register(
  SRCS "app_main.c" "pcm5102_output.c"
  INCLUDE_DIRS "."
  REQUIRES dream_rx esp_audio_codec esp_driver_i2s esp_timer heap
  EMBED_FILES "${IQ_FIXTURE}"
)
