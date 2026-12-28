if(DEFINED ENV{FDK_AAC_DIR})
  set(FDK_AAC_DIR "$ENV{FDK_AAC_DIR}")
elseif(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fdk-aac/libAACdec/src/aacdecoder_lib.cpp")
  set(FDK_AAC_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fdk-aac")
else()
  # Developer convenience for the source tree used during the first pilot.
  set(FDK_AAC_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../fdk-aac")
endif()

if(NOT EXISTS "${FDK_AAC_DIR}/libAACdec/src/aacdecoder_lib.cpp")
  message(FATAL_ERROR
    "FDK-AAC source not found at ${FDK_AAC_DIR}; set FDK_AAC_DIR")
endif()

# Receiver-only subset of upstream FDK-AAC 2.0.3. Excluding AAC/SBR/MPS
# encoders saves substantial flash and avoids pulling their large static work
# buffers into an 8 MiB target.
set(FDK_DECODER_MODULES
  libAACdec libArithCoding libDRCdec libMpegTPDec libPCMutils libSACdec
  libSBRdec libFDK libSYS)
set(FDK_DECODER_SOURCES)
foreach(module IN LISTS FDK_DECODER_MODULES)
  file(GLOB module_sources "${FDK_AAC_DIR}/${module}/src/*.cpp")
  list(APPEND FDK_DECODER_SOURCES ${module_sources})
endforeach()

idf_component_register(
  SRCS ${FDK_DECODER_SOURCES}
  INCLUDE_DIRS
    "${FDK_AAC_DIR}/libAACdec/include"
    "${FDK_AAC_DIR}/libAACenc/include"
    "${FDK_AAC_DIR}/libSYS/include"
  PRIV_INCLUDE_DIRS
    "${FDK_AAC_DIR}/libArithCoding/include"
    "${FDK_AAC_DIR}/libDRCdec/include"
    "${FDK_AAC_DIR}/libMpegTPDec/include"
    "${FDK_AAC_DIR}/libPCMutils/include"
    "${FDK_AAC_DIR}/libSACdec/include"
    "${FDK_AAC_DIR}/libSBRdec/include"
    "${FDK_AAC_DIR}/libFDK/include")

target_compile_options(${COMPONENT_LIB} PRIVATE
  -O3 -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti
  -Wno-error -Wno-unused-function -Wno-unused-variable
  -Wno-unused-but-set-variable -Wno-maybe-uninitialized
  -Wno-shift-negative-value -Wno-stringop-overflow)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
  DREAM_FDK_ESP32=1
  # Use one explicitly defined fixed-point arithmetic/table profile on P4,
  # S3 and the host qualification oracle. RISC-V already selected this
  # profile implicitly; making it explicit prevents target drift.
  FDK_FORCE_PORTABLE_ARITH=1)
