set(DREAM_SRC "${CMAKE_CURRENT_LIST_DIR}/../../../dream-2.3/src")

file(GLOB_RECURSE DREAM_RX_SOURCES
  "${DREAM_SRC}/*.cpp" "${DREAM_SRC}/*.c")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/(GUI-QT|util-QT|main-Qt|android|linux|windows)/")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/(main|DrmTransmitter|DrmSimulation|SimulationParameters|ctransmitdata|AudioInputFactory|darkmode)\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/drmchannel/ChannelSimulation\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/SDC/SDCTransmit\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/sourcedecoders/(aac_codec|ffmpeg_aac_codec|opus_codec)\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/mlc/TrellisUpdate(MMX|SSE2)\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/sound/(audiofilein|drm_portaudio|drm_pulseaudio|drm_soapySDR|soundnull)\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/sound/pa_ringbuffer\\.c$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/MDI/PacketSocketHTTP\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/MDI/PacketSourceFile\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/util/Hamlib\\.cpp$")
list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
  "/datadecoding/Experiment\\.cpp$")

set(DREAM_XHE_CODEC "libxaac" CACHE STRING
  "xHE-AAC decoder backend: libxaac or fdk")
if(DEFINED ENV{DREAM_XHE_CODEC})
  # Set the normal variable after the cache declaration. ESP-IDF executes this
  # file once during its early dependency scan (before -D cache arguments are
  # fully available) and again for the real build; the environment value must
  # win in both passes or the archive order is computed for the wrong codec.
  set(DREAM_XHE_CODEC "$ENV{DREAM_XHE_CODEC}")
endif()
set_property(CACHE DREAM_XHE_CODEC PROPERTY STRINGS libxaac fdk)
if(DREAM_XHE_CODEC STREQUAL "fdk")
  list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
    "/sourcedecoders/libxaac_codec\\.cpp$")
  set(DREAM_CODEC_COMPONENT fdk_aac_port)
  if(DEFINED ENV{FDK_AAC_DIR})
    set(DREAM_FDK_SOURCE_DIR "$ENV{FDK_AAC_DIR}")
  else()
    set(DREAM_FDK_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../fdk-aac")
  endif()
  # ESP-IDF performs an early component-dependency expansion before all cache
  # overrides are available.  Export the two FDK public include directories
  # explicitly as well, so selecting FDK never inherits libxaac's headers from
  # a stale/early dependency graph.
  set(DREAM_CODEC_INCLUDE_DIRS
    "${DREAM_FDK_SOURCE_DIR}/libAACdec/include"
    "${DREAM_FDK_SOURCE_DIR}/libSYS/include")
elseif(DREAM_XHE_CODEC STREQUAL "libxaac")
  list(FILTER DREAM_RX_SOURCES EXCLUDE REGEX
    "/sourcedecoders/fdk_aac_codec\\.cpp$")
  set(DREAM_CODEC_COMPONENT libxaac_port)
else()
  message(FATAL_ERROR "DREAM_XHE_CODEC must be libxaac or fdk")
endif()

idf_component_register(
  SRCS "dream_esp32.cpp" ${DREAM_RX_SOURCES}
  INCLUDE_DIRS "include" "${DREAM_SRC}" ${DREAM_CODEC_INCLUDE_DIRS}
  REQUIRES ${DREAM_CODEC_COMPONENT} dream_fixed heap esp_timer esp_rom lwip
)

# Audio checksum stability must not depend on the broad DSP fast-math switch.
# This one source contains the 32-to-48 kHz floating-point FIR accumulation;
# keep its operation order and rounding points identical across Xtensa and
# RISC-V while allowing the channel/OFDM hot paths to remain aggressively
# optimized.
set_source_files_properties(
  "${DREAM_SRC}/resample/caudioresample.cpp"
  PROPERTIES COMPILE_OPTIONS "-fno-fast-math;-ffp-contract=off")

option(DREAM_FIXED_OFDM "Use the Q15 9x128 Mode-A OFDM FFT" ON)
option(DREAM_FIXED_TIMESYNC "Use the Q15 ESP-DSP time-sync FIR" ON)
option(DREAM_FIXED_FEC "Use the fixed-point MCU Viterbi backend" ON)
option(DREAM_ESP32_DUAL_CORE_AUDIO
  "Pipeline xHE-AAC on the second ESP32-P4 core" ON)
option(DREAM_ESP32_AUDIO_STACK_PSRAM
  "Place the xHE-AAC worker stack in PSRAM instead of static internal RAM" OFF)
set(DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH "4" CACHE STRING
  "Queued DRM audio superframes awaiting xHE-AAC decode")
set(DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH "4" CACHE STRING
  "Queued decoded PCM superframes awaiting receiver drain")
set(DREAM_ESP32_AUDIO_TASK_PRIORITY "19" CACHE STRING
  "Core-1 xHE-AAC worker priority (PCM feeder remains priority 20)")
option(DREAM_ESP32_TRACE_LARGE_ALLOCS
  "Trace Dream C++ allocations of 32 KiB or larger" OFF)
option(DREAM_ESP32_FAST_MATH
  "Allow finite-only/unsafe floating-point transforms in the DRM DSP loops" OFF)
option(DREAM_PCM_PARITY_TRACE
  "Log per-access-unit raw FDK PCM hashes for cross-target diagnostics" OFF)
set(DREAM_XHE_STATIC_ARENA_BYTES "0" CACHE STRING
  "Linker-reserved PSRAM bytes for the reusable xHE-AAC persistent/scratch arena")
set(DREAM_ESP32_INTERNAL_ALLOC_MAX "0" CACHE STRING
  "Largest small Dream C++ allocation preferentially placed in internal SRAM")
set(DREAM_ESP32_INTERNAL_ALLOC_RESERVE "98304" CACHE STRING
  "Internal SRAM low-water mark preserved by the small-object allocator")
set(DREAM_JOURNALINE_CACHE_BYTES "262144" CACHE STRING
  "Maximum lazy Journaline object cache on the MCU")
foreach(integer_option DREAM_XHE_STATIC_ARENA_BYTES
                       DREAM_ESP32_INTERNAL_ALLOC_MAX
                       DREAM_ESP32_INTERNAL_ALLOC_RESERVE
                       DREAM_JOURNALINE_CACHE_BYTES
                       DREAM_ESP32_AUDIO_TASK_PRIORITY)
  if(NOT ${integer_option} MATCHES "^[0-9]+$")
    message(FATAL_ERROR "${integer_option} must be an integer")
  endif()
endforeach()

target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_PORTABLE=1 DREAM_PORTABLE_FFT=1 DREAM_REAL_FLOAT=1 DREAM_ESP32=1
  DREAM_JOURNALINE_CACHE_BYTES=${DREAM_JOURNALINE_CACHE_BYTES}
  DREAM_XHE_STATIC_ARENA_BYTES=${DREAM_XHE_STATIC_ARENA_BYTES}
  DREAM_ESP32_INTERNAL_ALLOC_MAX=${DREAM_ESP32_INTERNAL_ALLOC_MAX}
  DREAM_ESP32_INTERNAL_ALLOC_RESERVE=${DREAM_ESP32_INTERNAL_ALLOC_RESERVE}
  DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH=${DREAM_ESP32_AUDIO_JOB_QUEUE_DEPTH}
  DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH=${DREAM_ESP32_AUDIO_RESULT_QUEUE_DEPTH}
  DREAM_ESP32_AUDIO_TASK_PRIORITY=${DREAM_ESP32_AUDIO_TASK_PRIORITY}
  kiss_fft_scalar=float HAVE_STDINT_H=1 STDC_HEADERS=1
  EXECUTABLE_NAME=dream)
if(DREAM_XHE_CODEC STREQUAL "fdk")
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    HAVE_LIBFDK_AAC=1 HAVE_USAC=1 DREAM_FDK_DECODER_ONLY=1
    DREAM_XHE_CODEC_FDK=1)
else()
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    HAVE_LIBXAAC=1 DREAM_XHE_CODEC_LIBXAAC=1)
endif()
if(DREAM_FIXED_OFDM)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_OFDM=1)
endif()
if(DREAM_FIXED_TIMESYNC)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_TIMESYNC=1)
endif()
if(DREAM_FIXED_FEC)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_FEC=1)
  if(IDF_TARGET STREQUAL "esp32p4")
    target_sources(${COMPONENT_LIB} PRIVATE "dream_viterbi_p4.S")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DREAM_FIXED_FEC_P4=1)
  endif()
endif()
if(DREAM_ESP32_DUAL_CORE_AUDIO)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_ESP32_DUAL_CORE_AUDIO=1)
endif()
if(DREAM_ESP32_AUDIO_STACK_PSRAM)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_ESP32_AUDIO_STACK_PSRAM=1)
endif()
if(DREAM_ESP32_TRACE_LARGE_ALLOCS)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_ESP32_TRACE_LARGE_ALLOCS=1)
endif()
if(DREAM_PCM_PARITY_TRACE)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_PCM_PARITY_TRACE=1)
endif()
target_compile_options(${COMPONENT_LIB} PRIVATE
  -O3 -ffunction-sections -fdata-sections -fexceptions -frtti
  -Wno-error -Wno-unused-parameter -Wno-sign-compare -Wno-deprecated-copy
  -Wno-missing-field-initializers)
if(DREAM_ESP32_FAST_MATH)
  # The ESP32-S3 compiler cannot automatically synthesize arbitrary AES3 PIE
  # vector instructions from C++, but these flags expose its hardware FPU and
  # reciprocal/association optimizations in the float-heavy channel estimator.
  # Keep this selectable because the transforms deliberately relax IEEE edge
  # semantics; the split receiver's live FAC/SDC/MSC lock is the acceptance
  # gate.
  target_compile_options(${COMPONENT_LIB} PRIVATE
    -ffast-math -fno-math-errno -fno-trapping-math)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE
    DREAM_ESP32_FAST_MATH=1)
endif()
