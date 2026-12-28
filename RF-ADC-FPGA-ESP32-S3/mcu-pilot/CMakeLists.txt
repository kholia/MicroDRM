cmake_minimum_required(VERSION 3.16)

if(DEFINED ENV{IDF_PATH})
  # Resolve only the firmware's transitive component dependencies.  Without
  # this IDF configures and (on a clean build) compiles unrelated stacks such
  # as Bluetooth, HTTP, FATFS, OpenThread, and display drivers.
  set(COMPONENTS main)
  include($ENV{IDF_PATH}/tools/cmake/project.cmake)
  project(dream_mcu_pilot)
  return()
endif()

project(dream_mcu_pilot_host C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
enable_testing()

add_library(dream_pilot_core components/dream_portable/dream_pilot.c)
target_include_directories(dream_pilot_core PUBLIC components/dream_portable/include)
target_compile_options(dream_pilot_core PRIVATE -Wall -Wextra -Werror)

add_library(dream_fixed_core components/dream_fixed/dream_fixed.c)
target_include_directories(dream_fixed_core PUBLIC components/dream_fixed/include)
target_compile_options(dream_fixed_core PRIVATE -O3 -Wall -Wextra -Werror)

add_executable(pilot_core_test tests/test_pilot.c)
target_link_libraries(pilot_core_test PRIVATE dream_pilot_core)
add_test(NAME pilot_core_test COMMAND pilot_core_test)

add_executable(fixed_frontend_test tests/test_fixed_frontend.c)
target_link_libraries(fixed_frontend_test PRIVATE dream_fixed_core m)
add_test(NAME fixed_frontend_test COMMAND fixed_frontend_test)

add_executable(fixed_frontend_benchmark tests/fixed_frontend_benchmark.c)
target_link_libraries(fixed_frontend_benchmark PRIVATE dream_fixed_core dream_pilot_core m)

add_executable(pilot_fixture_benchmark tests/pilot_fixture_benchmark.c)
target_link_libraries(pilot_fixture_benchmark PRIVATE dream_pilot_core)

set(HOST_IQ_FIXTURE
  "${CMAKE_CURRENT_SOURCE_DIR}/assets/fmgold_xhe_modeb_9khz_48k.cs8")
if(EXISTS "${HOST_IQ_FIXTURE}")
  add_test(NAME drm_cp_sync_fixture
    COMMAND pilot_fixture_benchmark "${HOST_IQ_FIXTURE}")
  set_tests_properties(drm_cp_sync_fixture PROPERTIES
    PASS_REGULAR_EXPRESSION "drm_mode=A.*prominence_q8=2048")
endif()

set(LIBXAAC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vendor/libxaac" CACHE PATH
  "Path to the vendored or an external pinned libxaac decoder")
set(DREAM_XHE_MAX_CHANNELS "2" CACHE STRING "Maximum xHE-AAC core channels")
set(DREAM_XHE_COMPILED_CHANNELS "6" CACHE STRING
  "Compile-time libxaac channel workspace count")
set(DREAM_XHE_COMPILED_ELEMENTS "10" CACHE STRING
  "Compile-time libxaac AAC bitstream-element slots")
if(DREAM_XHE_COMPILED_CHANNELS LESS 2)
  message(FATAL_ERROR
    "libxaac mono SBR still requires two compiled channel workspaces")
endif()
if(DREAM_XHE_COMPILED_CHANNELS LESS DREAM_XHE_MAX_CHANNELS)
  message(FATAL_ERROR
    "DREAM_XHE_COMPILED_CHANNELS must cover DREAM_XHE_MAX_CHANNELS")
endif()
if(DREAM_XHE_COMPILED_ELEMENTS LESS 2)
  message(FATAL_ERROR
    "libxaac xHE-AAC/SBR needs at least two bitstream-element slots")
endif()
option(DREAM_XHE_ERROR_CONCEALMENT "Enable libxaac frame error concealment" ON)
option(DREAM_XHE_NO_MPS
  "Exclude the unused legacy HE-AAC MPS buffer (MPS-212 remains enabled)" OFF)
set(DREAM_XHE_MPS_MAX_TIME_SLOTS "72" CACHE STRING
  "Maximum MPS-212 frame slots (DRM xHE-AAC uses 32)")
option(DREAM_XHE_NO_MPEGD_DRC
  "Exclude the unused embedded MPEG-D DRC configuration from the DRM decoder" ON)
if(LIBXAAC_DIR)
  if(NOT EXISTS "${LIBXAAC_DIR}/decoder/ixheaacd_api.c")
    message(FATAL_ERROR "LIBXAAC_DIR is not a libxaac checkout")
  endif()
  file(GLOB XAAC_DECODER_SOURCES CONFIGURE_DEPENDS "${LIBXAAC_DIR}/decoder/*.c")
  file(GLOB XAAC_DRC_SOURCES CONFIGURE_DEPENDS "${LIBXAAC_DIR}/decoder/drc_src/*.c")
  file(GLOB XAAC_COMMON_SOURCES CONFIGURE_DEPENDS "${LIBXAAC_DIR}/common/*.c")
  add_library(xaac_port STATIC
    components/libxaac_port/xheaac_decoder.c
    ${XAAC_DECODER_SOURCES} ${XAAC_DRC_SOURCES} ${XAAC_COMMON_SOURCES}
    "${LIBXAAC_DIR}/decoder/x86/ixheaacd_function_selector_x86.c"
    "${LIBXAAC_DIR}/decoder/generic/ixheaacd_qmf_dec_generic.c")
  target_include_directories(xaac_port PUBLIC
    components/libxaac_port/include
    "${LIBXAAC_DIR}/decoder" "${LIBXAAC_DIR}/decoder/drc_src"
    "${LIBXAAC_DIR}/common")
  # Keep the upstream-validated optimization level for bit-exact PCM. Per-
  # function sections let the final firmware discard codec modes unreachable
  # from the xHE-AAC/DRM adapter instead of retaining whole translation units.
  target_compile_options(xaac_port PRIVATE -O3 -ffunction-sections
    -fdata-sections -fwrapv -U__ARM_NEON__
    -D__ARM_NEON__=0
    -Wno-unused-function -Wno-unused-variable)
  target_compile_definitions(xaac_port PRIVATE
    DREAM_XHE_MAX_CHANNELS=${DREAM_XHE_MAX_CHANNELS}
    DREAM_XHE_COMPILED_CHANNELS=${DREAM_XHE_COMPILED_CHANNELS}
    DREAM_XHE_COMPILED_ELEMENTS=${DREAM_XHE_COMPILED_ELEMENTS}
    DREAM_XHE_MPS_MAX_TIME_SLOTS=${DREAM_XHE_MPS_MAX_TIME_SLOTS}
    DREAM_XHE_ERROR_CONCEALMENT=$<BOOL:${DREAM_XHE_ERROR_CONCEALMENT}>)
  if(DREAM_XHE_NO_MPS)
    target_compile_definitions(xaac_port PRIVATE
      DREAM_XHE_NO_LEGACY_MPS_BUFFER=1)
  endif()
  if(DREAM_XHE_NO_MPEGD_DRC)
    target_compile_definitions(xaac_port PRIVATE DREAM_XHE_NO_MPEGD_DRC=1)
  endif()
  target_link_libraries(xaac_port PUBLIC m)

  add_executable(xheaac_memory_probe tests/xheaac_memory_probe.c)
  target_link_libraries(xheaac_memory_probe PRIVATE xaac_port)

  add_executable(xheaac_drm_config_test tests/xheaac_drm_config_test.c)
  target_link_libraries(xheaac_drm_config_test PRIVATE xaac_port)
  add_test(NAME xheaac_drm_config COMMAND xheaac_drm_config_test)

  add_executable(xheaac_stream_benchmark tests/xheaac_stream_benchmark.c)
  target_link_libraries(xheaac_stream_benchmark PRIVATE xaac_port)

  if(DREAM_XHE_NO_MPS)
    add_test(NAME xheaac_8mib_memory_gate
      COMMAND xheaac_memory_probe 8388608)
    set(XHE_RAW "${CMAKE_CURRENT_SOURCE_DIR}/assets/sintel_24kbps.raw")
    set(XHE_SIZES "${CMAKE_CURRENT_SOURCE_DIR}/assets/sintel_24kbps.sizes")
    if(EXISTS "${XHE_RAW}" AND EXISTS "${XHE_SIZES}")
      add_test(NAME xheaac_pcm_regression
        COMMAND xheaac_stream_benchmark "${XHE_RAW}" "${XHE_SIZES}")
      set_tests_properties(xheaac_pcm_regression PROPERTIES
        PASS_REGULAR_EXPRESSION "pcm_hash=9d18ac2f55b00f03")
    endif()
  endif()
endif()
