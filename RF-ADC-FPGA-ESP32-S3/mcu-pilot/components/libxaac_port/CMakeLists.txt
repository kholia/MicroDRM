if(DEFINED ENV{LIBXAAC_DIR})
  set(LIBXAAC_DIR "$ENV{LIBXAAC_DIR}")
else()
  set(LIBXAAC_DIR "${CMAKE_CURRENT_LIST_DIR}/../../vendor/libxaac")
endif()

if(NOT EXISTS "${LIBXAAC_DIR}/decoder/ixheaacd_api.c")
  message(FATAL_ERROR "vendored libxaac decoder not found; set LIBXAAC_DIR to override")
endif()

file(GLOB XAAC_DECODER_SOURCES "${LIBXAAC_DIR}/decoder/*.c")
file(GLOB XAAC_DRC_SOURCES "${LIBXAAC_DIR}/decoder/drc_src/*.c")
file(GLOB XAAC_COMMON_SOURCES "${LIBXAAC_DIR}/common/*.c")
list(APPEND XAAC_DECODER_SOURCES
  "${LIBXAAC_DIR}/decoder/x86/ixheaacd_function_selector_x86.c"
  "${LIBXAAC_DIR}/decoder/generic/ixheaacd_qmf_dec_generic.c")

idf_component_register(
  SRCS "xheaac_decoder.c" ${XAAC_DECODER_SOURCES} ${XAAC_DRC_SOURCES} ${XAAC_COMMON_SOURCES}
  INCLUDE_DIRS "include" "${LIBXAAC_DIR}/decoder" "${LIBXAAC_DIR}/decoder/drc_src" "${LIBXAAC_DIR}/common"
)

# The selector is portable C despite its historical x86 directory name. The
# upstream generic selector is stale and does not match current function types.
target_compile_options(${COMPONENT_LIB} PRIVATE
  -O3 -ffunction-sections -fdata-sections -fwrapv
  -U__ARM_NEON__ -D__ARM_NEON__=0
  -Wno-unused-function -Wno-unused-variable
  -Wno-maybe-uninitialized -Wno-format
  -Wno-clobbered -Wno-unused-but-set-parameter
  -Wno-stringop-overflow -Wno-address -Wno-error)

# The DRM xHE-AAC profile still uses MPEG Surround 2-1-2 for parametric
# stereo. Only the separate legacy HE-AAC MPS buffer is omitted. MPS-212
# itself stays enabled and is bounded to DRM's 32-slot USAC frame profile.
option(DREAM_XHE_ERROR_CONCEALMENT
  "Enable libxaac frame error concealment" OFF)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_XHE_MAX_CHANNELS=1
  DREAM_XHE_COMPILED_CHANNELS=2
  DREAM_XHE_COMPILED_ELEMENTS=2
  DREAM_XHE_MPS_MAX_TIME_SLOTS=32
  DREAM_XHE_ERROR_CONCEALMENT=$<BOOL:${DREAM_XHE_ERROR_CONCEALMENT}>
  DREAM_XHE_NO_LEGACY_MPS_BUFFER=1 DREAM_XHE_NO_MPEGD_DRC=1)
