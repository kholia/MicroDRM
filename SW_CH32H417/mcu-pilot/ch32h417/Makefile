# CH32H417 V5F flash-sizing build for the complete embedded Dream receive path.
# The prerecorded IQ fixture is deliberately not linked into this image.

CROSS_COMPILE ?= riscv-none-elf-
CC      := $(CROSS_COMPILE)gcc
CXX     := $(CROSS_COMPILE)g++
CXX_FOR_BUILD ?= c++
CC_FOR_BUILD ?= cc
AR      := $(CROSS_COMPILE)ar
OBJCOPY := $(CROSS_COMPILE)objcopy
SIZE    := $(CROSS_COMPILE)size
NM      := $(CROSS_COMPILE)nm
READELF := $(CROSS_COMPILE)readelf
OBJDUMP := $(CROSS_COMPILE)objdump
ELF_SIZE_ANALYZE ?= elf-size-analyze
CLANG ?= clang
CLANGXX ?= clang++
CLANG_TIDY ?= clang-tidy
PYTHON ?= python3
# Centered reception keeps both sides of the local 1 MHz DRM channel.
# The old Pune lower-edge profiles are still selected with RF_INPUT_MODE=usb.
RF_INPUT_MODE ?= $(if $(filter 1,$(WIDE_DRM) $(V3F_DDC)),usb,centered)
ifeq ($(RF_INPUT_MODE),centered)
ifeq ($(WIDE_DRM),1)
$(error WIDE_DRM=1 requires RF_INPUT_MODE=usb)
endif
RF_TUNE_HZ ?= 1000000
CENTERED_ADC_RATE ?= 2500000
LIVE_RF_ADC_SAMPLE_RATE := $(CENTERED_ADC_RATE)
ifeq ($(filter $(CENTERED_ADC_RATE),444444 800000 1250000 2222222 2500000),)
$(error CENTERED_ADC_RATE must be 444444, 800000, 1250000, 2222222, or 2500000)
endif
ifneq ($(filter 444444-1 800000-1 2222222-1,$(CENTERED_ADC_RATE)-$(V3F_DDC)),)
$(error CENTERED_ADC_RATE=$(CENTERED_ADC_RATE) requires the monolithic V5F front end)
endif
LIVE_RF_INPUT_STRIDE ?= 1
ifneq ($(LIVE_RF_INPUT_STRIDE),1)
$(error centered input requires LIVE_RF_INPUT_STRIDE=1)
endif
ifeq ($(CENTERED_ADC_RATE),444444)
LIVE_RF_CIC_DECIMATION := 8
ifneq ($(RF_TUNE_HZ),1000000)
$(error CENTERED_ADC_RATE=444444 requires RF_TUNE_HZ=1000000)
endif
else ifeq ($(CENTERED_ADC_RATE),800000)
# Use LIVE_RF_CIC_DECIMATION=16 to select the 50 ksps intermediate grid.
LIVE_RF_CIC_DECIMATION := 4
else
LIVE_RF_CIC_DECIMATION := $(if $(filter 1250000,$(CENTERED_ADC_RATE)),5,10)
endif
LIVE_RF_CIC_GAIN_SHIFT ?= 0
else ifeq ($(RF_INPUT_MODE),usb)
RF_TUNE_HZ ?= 778000
LIVE_RF_ADC_SAMPLE_RATE := 2000000
else
$(error RF_INPUT_MODE must be centered or usb)
endif
LIVE_RF_INPUT_MODE_FLAGS = -DDREAM_CH32_RF_USB_INPUT=$(if $(filter usb,$(RF_INPUT_MODE)),1,0)
# The default applies a 17-tap RF filter before 8:1 sampling to
# suppress the measured 521 kHz blocker and the full 500-550 kHz alias band.
LIVE_RF_INPUT_STRIDE ?= 8
LIVE_RF_PREFILTER_8X ?= $(if $(filter 8,$(LIVE_RF_INPUT_STRIDE)),1,0)
ifeq ($(RF_INPUT_MODE),usb)
ifeq ($(LIVE_RF_INPUT_STRIDE),1)
LIVE_RF_CIC_DECIMATION := 8
LIVE_RF_CIC_GAIN_SHIFT ?= 4
else ifeq ($(LIVE_RF_INPUT_STRIDE),2)
LIVE_RF_CIC_DECIMATION := 4
LIVE_RF_CIC_GAIN_SHIFT ?= 4
else ifeq ($(LIVE_RF_INPUT_STRIDE),8)
LIVE_RF_CIC_DECIMATION := 1
LIVE_RF_CIC_GAIN_SHIFT ?= $(if $(filter 1,$(V3F_DDC)),1,$(if $(filter 1,$(LIVE_RF_PREFILTER_8X)),3,0))
else
$(error LIVE_RF_INPUT_STRIDE must be 1, 2 or 8)
endif
endif
LIVE_RF_POST_GAIN_SHIFT ?= $(if $(filter usb-1,$(RF_INPUT_MODE)-$(V3F_DDC)),1,2)
ifeq ($(V3F_DDC),1)
# Preserve the V3F/V5F SRAM contract at either ADC rate.
LIVE_RF_DMA_BLOCK_SAMPLES := $(if $(filter 1250000,$(LIVE_RF_ADC_SAMPLE_RATE)),400,800)
LIVE_RF_MAX_OUTPUT_PAIRS := 20
else
# At 800 ksps use the same 800 us bank cadence as the 1.25 Msps profile.
ifeq ($(LIVE_RF_ADC_SAMPLE_RATE),444444)
LIVE_RF_DMA_BLOCK_SAMPLES := 352
else ifeq ($(LIVE_RF_ADC_SAMPLE_RATE),800000)
LIVE_RF_DMA_BLOCK_SAMPLES := 640
else
LIVE_RF_DMA_BLOCK_SAMPLES := $(if $(filter centered,$(RF_INPUT_MODE)),1000,1600)
endif
LIVE_RF_MAX_OUTPUT_PAIRS := $(if $(filter 2500000,$(LIVE_RF_ADC_SAMPLE_RATE)),20,40)
endif
LIVE_RF_DEFS = -DDREAM_CH32_RF_ADC_SAMPLE_RATE=$(LIVE_RF_ADC_SAMPLE_RATE)u \
  -DDREAM_CH32_RF_INPUT_STRIDE=$(LIVE_RF_INPUT_STRIDE)u \
  -DDREAM_CH32_RF_CIC_DECIMATION=$(LIVE_RF_CIC_DECIMATION)u \
  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=$(LIVE_RF_DMA_BLOCK_SAMPLES)u \
  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=$(LIVE_RF_MAX_OUTPUT_PAIRS)u \
  $(if $(filter 1,$(LIVE_RF_PREFILTER_8X)),-DDREAM_CH32_RF_PREFILTER_8X=1,)
LIVE_RF_GAIN_DEFS = -DDREAM_CH32_RF_CIC_GAIN_SHIFT=$(LIVE_RF_CIC_GAIN_SHIFT)u \
  -DDREAM_CH32_RF_POST_GAIN_SHIFT=$(LIVE_RF_POST_GAIN_SHIFT)u
LIVE_RF_PROFILE ?= 0
LIVE_RF_PROFILE_FLAGS := $(if $(filter 1,$(LIVE_RF_PROFILE)),-DDREAM_CH32_RF_PROFILE_STAGES=1,)
# The measured flash NCO took 730,777 cycles on the first 1,600-sample bank.
# A 2 KiB full sine table fits V5F DTCM and supplies cosine by a quarter-turn.
LIVE_RF_NCO_STYLE ?= $(if $(filter 1,$(V3F_DDC)),quarter,sine)
ifeq ($(filter $(LIVE_RF_NCO_STYLE),sine quarter flash),)
$(error LIVE_RF_NCO_STYLE must be sine, quarter or flash)
endif
LIVE_RF_NCO_FLAGS := $(if $(filter sine,$(LIVE_RF_NCO_STYLE)),-DDREAM_CH32_RF_FULL_SINE_DTCM=1,) \
  $(if $(filter flash,$(LIVE_RF_NCO_STYLE)),-DDREAM_CH32_RF_FULL_NCO_FLASH=1,)
# The centered 2.5 Msps ADC needs more bank timing headroom.
LIVE_RF_SHORT_NARROW ?= $(if $(filter centered,$(RF_INPUT_MODE)),1,0)
LIVE_RF_SHORT_NARROW_FLAGS := $(if $(filter 1,$(LIVE_RF_SHORT_NARROW)),-DDREAM_CH32_RF_SHORT_NARROW_FIR=1,)
LIVE_RF_TRIM_RESAMPLER ?= $(if $(filter centered,$(RF_INPUT_MODE)),1,0)
LIVE_RF_TRIM_RESAMPLER_FLAGS := $(if $(filter 1,$(LIVE_RF_TRIM_RESAMPLER)),-DDREAM_CH32_RF_TRIM_RESAMPLER=1,)

PORT_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ROOT_DIR := $(abspath $(PORT_DIR)/../..)
DREAM_DIR := $(ROOT_DIR)/dream-2.3/src
FDK_DIR := $(ROOT_DIR)/fdk-aac
FDK_PORT := $(FDK_DIR)/ports/ch32h417
EVT_DIR := $(ROOT_DIR)/EVT
AAC_BACKEND ?= fdk
BUILD_DIR ?= $(PORT_DIR)/build$(if $(filter ffmpeg,$(AAC_BACKEND)),-ffmpeg-o3,)
FFMPEG_SRC ?= $(abspath $(ROOT_DIR)/../FFmpeg)
ICACHE_FLAGS ?= -DDREAM_CH32_ENABLE_ICACHE=1
# Stream the mono QMF synthesis rows and trade 24 KiB of ITCM storage
# for the AAC routines that run on each frame.
V5F_CODEC_ITCM ?= 0
ifeq ($(V5F_CODEC_ITCM),1)
ifneq ($(filter ffmpeg,$(AAC_BACKEND))-$(filter 1,$(V3F_DDC)),ffmpeg-)
$(error V5F_CODEC_ITCM=1 requires AAC_BACKEND=ffmpeg and V3F_DDC=0)
endif
CODEC_ITCM_SUFFIX := -itcm
CODEC_ITCM_DEFS := -DDREAM_CH32_CODEC_ITCM=1
FFMPEG_QMF_FLAGS := -DFFMPEG_MCU_STREAMING_QMF=1
FFMPEG_ITCM_FLAGS := $(FFMPEG_QMF_FLAGS) -DFFMPEG_MCU_ITCM_CODEC=1
endif
FFMPEG_CH32_BUILD ?= $(BUILD_DIR)/ffmpeg-ch32$(CODEC_ITCM_SUFFIX)$(USB_ITCM_SUFFIX)
FFMPEG_CH32_HOST_BUILD ?= $(BUILD_DIR)/ffmpeg-host$(CODEC_ITCM_SUFFIX)
LINKER_SCRIPT := $(PORT_DIR)/ld/ch32h417_v5f.ld

# Every platform object is built from source and the V5F startup enables
# mstatus.FS, so use the hard single-float ABI.  An ilp32 build makes newlib's
# transcendental functions pull in software float even when application code
# itself contains F instructions.
# CH32H417 V5F hardware was qualified to execute Zbb MIN on-device and the
# Zbb image passed the fixed-IQ decoder/hash regression. Keep it enabled by
# default for CH32 builds; WITH_ZBB=0 remains the portable fallback. Use an
# explicit filter because GNU make treats the string "0" as true in $(if).
WITH_ZBB ?= 1
ZBB_ARCH_EXT := $(if $(filter 1 yes true,$(WITH_ZBB)),_zbb,)
ARCH_FLAGS ?= -march=rv32imafc$(ZBB_ARCH_EXT)_zicsr_zifencei \
  -mabi=ilp32f
OPT_FLAGS ?= $(if $(filter ffmpeg,$(AAC_BACKEND)),-O3,-Os)
COMMON_FLAGS := $(ARCH_FLAGS) $(OPT_FLAGS) -ffunction-sections -fdata-sections \
  -fno-common -DNDEBUG -fstack-usage -Werror=stack-usage=6144 \
  -MMD -MP -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
  -Wno-missing-field-initializers
include $(PORT_DIR)/libc.mk
COMMON_FLAGS += $(LIBC_SPECS)
CFLAGS := $(COMMON_FLAGS) -std=gnu11
CXXFLAGS := $(COMMON_FLAGS) -std=gnu++11 -Wno-deprecated-copy -fno-exceptions -fno-rtti \
  -fno-use-cxa-atexit -fno-threadsafe-statics -fvisibility=hidden
DREAM_DEFS := -DDREAM_PORTABLE=1 -DDREAM_PORTABLE_FFT=1 \
  -DDREAM_REAL_FLOAT=1 -DDREAM_ESP32=1 -DDREAM_EMBEDDED_IO=1 \
  -DDREAM_FIXED_FEC=1 -DDREAM_EMBEDDED_NO_RSCI=1 \
  -DDREAM_NO_EXCEPTIONS=1 -DDREAM_EMBEDDED_MINIMAL=1 \
  -DDREAM_EMBEDDED_DRM_ONLY=1 -DDREAM_CH32H417=1 \
  -DDREAM_CH32_LOW_MEMORY_CHANNEL_ESTIMATOR=1 \
  -DDREAM_CH32_COMPACT_EQUSIG=1 \
  -DDREAM_CH32_DEFER_PAYLOAD_UNTIL_LOCK=1 \
  -DDREAM_FREQ_ACQ_DROP_HISTORY=1 -DHAVE_USAC=1 \
  -DDREAM_JOURNALINE_CACHE_BYTES=12288 -DDREAM_JOURNALINE_MAX_OBJECTS=3 \
  -DDREAM_JOURNALINE_STATIC_OBJECTS=3 \
  -DDREAM_EMBEDDED_JOURNALINE_ONLY=1 \
  -DDREAM_DISABLE_PCM_QUALIFICATION_STATS=1 \
  -Dkiss_fft_scalar=float -DHAVE_STDINT_H=1 -DSTDC_HEADERS=1 \
  -Dtimegm=mktime -DEXECUTABLE_NAME=dream
# Qualification-only stage fingerprints. Never enable for live RF profiling.
ifeq ($(FEC_TRACE),1)
DREAM_DEFS += -DDREAM_CH32_FEC_TRACE=1
endif
# The V5F float trellis preserves marginal soft decisions, fixes host/MCU AU
# parity on the Pune fixture, and is faster than u16 scaling/quantization.
# Keep packed traceback (DREAM_CH32H417) regardless of metric representation.
# FEC_FLOAT=0 retains the old integer path for explicit A/B qualification.
# Use a separate BUILD_DIR/NATIVE_DIR when changing either qualification option.
FEC_FLOAT ?= 1
MSC_ITERATIONS ?= 1
XHE_PCM_RATE ?= 32000
ifeq ($(filter $(XHE_PCM_RATE),32000 48000),)
$(error XHE_PCM_RATE must be 32000 or 48000)
endif
DREAM_DEFS += -DDREAM_CH32_XHE_PCM_RATE=$(XHE_PCM_RATE)
DREAM_DEFS += -DDREAM_CH32_MSC_ITERATIONS=$(MSC_ITERATIONS)
# Keep arithmetic optimizations opt-in until host and target qualification.
CHANNEL_OPTIMIZATIONS ?= 0
ifeq ($(CHANNEL_OPTIMIZATIONS),1)
DREAM_DEFS += -DDREAM_CH32_FAST_EQUALIZATION=1
else
DREAM_DEFS += -DDREAM_CH32_DISABLE_ROTATION_CACHE=1 -DDREAM_CH32_DISABLE_WIENER_FACTOR_CACHE=1
endif
# Opt-in pilot phase recurrence for hardware and replay qualification.
PILOT_GRID_ROTATION ?= 0
ifeq ($(PILOT_GRID_ROTATION),1)
DREAM_DEFS += -DDREAM_CH32_PILOT_GRID_ROTATION=1
endif
SLIDING_MODE_SCORE ?= 0
ifeq ($(SLIDING_MODE_SCORE),1)
DREAM_DEFS += -DDREAM_CH32_SLIDING_MODE_SCORE=1
endif
# Experimental full-multiplex 18 kHz reception, retaining one audio service.
# Use a separate BUILD_DIR: this changes static storage and receiver layout.
WIDE_DRM ?= 0
ifeq ($(WIDE_DRM),1)
DREAM_DEFS += -DDREAM_CH32_AUDIO_ONLY=1 -DDREAM_CH32_COMPACT_CHANNEL_HISTORY=1 \
  -DDREAM_CH32_VITERBI_DECISION_ROWS=7376 -DDREAM_CH32_VITERBI_SHARED_ROWS=4608 \
  -DDREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES=8192 -DDREAM_CH32_WIDE_DRM=1
endif
# Split the PCM workspace between decoding and USB. In the USB-only image,
# the idle DAC DMA storage also backs USB bursts from lower-rate services.
PCM_OUTPUT ?= 1
PCM_I2S ?= 2
ifneq ($(PCM_I2S),2)
ifneq ($(PCM_I2S),3)
$(error PCM_I2S must be 2 or 3)
endif
endif
USB_AUDIO ?= 1
ifeq ($(USB_AUDIO),0)
LIVE_USB_AUDIO_DEFS := -DDREAM_CH32_NO_USB_AUDIO=1
endif
ifeq ($(AAC_BACKEND)-$(V3F_DDC)-$(WIDE_DRM)-$(XHE_PCM_RATE)-$(PCM_OUTPUT)-$(USB_AUDIO),ffmpeg-0-0-48000-1-0)
LIVE_USB_AUDIO_DEFS += -DDREAM_CH32_ASYNC_DAC_AUDIO=1 -DDREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES=12288
endif
DREAM_DEFS += $(LIVE_USB_AUDIO_DEFS)
ifeq ($(AAC_BACKEND)-$(V3F_DDC)-$(WIDE_DRM)-$(XHE_PCM_RATE)-$(PCM_OUTPUT)-$(USB_AUDIO),ffmpeg-0-0-48000-0-1)
LIVE_USB_AUDIO_DEFS := -DDREAM_CH32_ASYNC_USB_AUDIO=1 -DDREAM_EMBEDDED_AUDIO_TRANSFER_SAMPLES=12288
DREAM_DEFS += $(LIVE_USB_AUDIO_DEFS)
ifeq ($(V5F_CODEC_ITCM),1)
USB_ITCM_SUFFIX := -usb
USB_ITCM_DEFS := -DDREAM_CH32_USB_ITCM=1
FFMPEG_ITCM_FLAGS += -DFFMPEG_MCU_ITCM_USAC=1
endif
endif
ifeq ($(FEC_FLOAT),1)
DREAM_DEFS += -UDREAM_FIXED_FEC
endif
ifeq ($(V3F_DDC),1)
ifneq ($(AAC_BACKEND),ffmpeg)
$(error V3F_DDC=1 memory layout is currently qualified only for AAC_BACKEND=ffmpeg)
endif
DREAM_DEFS += -DDREAM_CH32_V3F_DDC_MEMORY=1
endif
ifeq ($(AAC_BACKEND),fdk)
DREAM_DEFS += -DHAVE_LIBFDK_AAC=1 -DDREAM_FDK_DECODER_ONLY=1 \
  -DDREAM_XHE_CODEC_FDK=1
else ifeq ($(AAC_BACKEND),ffmpeg)
DREAM_DEFS += -DHAVE_FFMPEG_AAC=1 -DDREAM_XHE_CODEC_FFMPEG=1 \
  -DDREAM_FFMPEG_MCU=1 -DDREAM_FFMPEG_CH32H417=1
else
$(error AAC_BACKEND must be fdk or ffmpeg)
endif
FDK_DEFS := -DFDK_CUSTOM_ALLOCATOR=1 -DFDK_CUSTOM_ALLOCATOR_OVERLAYS=1 \
  -DFDK_AAC_MAX_CHANNELS=2 -DFDK_AAC_MAX_FRAME_SAMPLES=2048 \
  -DFDK_TRANSPORT_BUFFER_BYTES=4096 \
  -DFDK_PCM_LIMITER_MAX_CHANNELS=2 \
  -DFDK_PCM_LIMITER_MAX_SAMPLE_RATE=48000 \
  -DFDK_WORKBUFFER5_FRAME_MULTIPLIER=1 \
  -DFDK_EXTERNAL_WORKBUFFER5=1 -DFDK_COMPACT_WORKBUFFER5=1 \
  -DFDK_FORCE_PORTABLE_ARITH=1 -DFDK_EMBEDDED_NO_STDIO=1 \
  -DFDK_DISABLE_UNSUPPORTED_CCE=1
LDFLAGS := $(ARCH_FLAGS) -nostartfiles $(LIBC_SPECS) \
  -Wl,--gc-sections \
  -Wl,--wrap=printf,--wrap=vprintf,--wrap=fprintf,--wrap=vfprintf \
  -Wl,--wrap=snprintf,--wrap=vsnprintf \
  -Wl,--wrap=puts,--wrap=fputs,--wrap=fputc \
  -Wl,--wrap=fopen,--wrap=fclose,--wrap=fread,--wrap=fwrite \
  -Wl,--wrap=fseek,--wrap=ftell,--wrap=feof,--wrap=fflush
LDFLAGS += -Wl,--wrap=__assert_func
ifneq ($(filter --specs=%picolibc.specs,$(LIBC_SPECS)),)
LDFLAGS += -Wl,--wrap=open,--wrap=fdopen,--wrap=clock
endif
LDFLAGS += -Wl,--wrap=rand,--wrap=srand
ifeq ($(V5F_CODEC_ITCM),1)
LDFLAGS += -Wl,--defsym=DREAM_CH32_CODEC_ITCM_LINK=1
ifneq ($(findstring DREAM_CH32_ASYNC_DAC_AUDIO,$(LIVE_USB_AUDIO_DEFS)),)
LDFLAGS += -Wl,--defsym=DREAM_CH32_DAC_ITCM_LINK=1
endif
endif
ifneq ($(USB_ITCM_DEFS),)
LDFLAGS += -Wl,--defsym=DREAM_CH32_USB_ITCM_LINK=1
endif
ifeq ($(AAC_BACKEND),ffmpeg)
LDFLAGS += -Wl,--wrap=ff_ps_init_common
LDFLAGS += -Wl,--wrap=avcodec_descriptor_get
LDFLAGS += -Wl,--wrap=av_malloc,--wrap=av_mallocz
endif
# Retain the read-only hardware-counter snapshot entry point even though the
# weak default telemetry publisher does not consume it.  Board UART/debugger
# code can query every stage without relinking the measured receiver graph.
LDFLAGS += -Wl,--undefined=dream_profile_get_stats

DREAM_INCLUDES := -I$(PORT_DIR)/include -I$(FDK_PORT)/include \
  -I$(ROOT_DIR)/mcu-pilot/components/dream_rx/include -I$(DREAM_DIR)
FDK_INCLUDES := -I$(FDK_DIR)/libAACdec/include -I$(FDK_DIR)/libSYS/include \
  -I$(FDK_DIR)/libArithCoding/include -I$(FDK_DIR)/libDRCdec/include \
  -I$(FDK_DIR)/libMpegTPDec/include -I$(FDK_DIR)/libPCMutils/include \
  -I$(FDK_DIR)/libSACdec/include -I$(FDK_DIR)/libSBRdec/include \
  -I$(FDK_DIR)/libFDK/include
SDK_INCLUDES := -I$(EVT_DIR)/EXAM/SRC/Core \
  -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc -I$(EVT_DIR)/EXAM/SRC/Debug \
  -I$(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User

# Match the proven ESP-IDF component's receive-only source selection.  Keep
# data services; the local one-shot inflater supports compressed Journaline
# without bringing a desktop zlib allocation model onto the MCU.
DREAM_SOURCES := $(shell find $(DREAM_DIR) -type f \( -name '*.cpp' -o -name '*.c' \) \
  ! -path '*/GUI-QT/*' ! -path '*/util-QT/*' ! -path '*/main-Qt/*' \
  ! -path '*/android/*' ! -path '*/linux/*' ! -path '*/windows/*' \
  ! -name 'main.cpp' ! -name 'DrmTransmitter.cpp' ! -name 'DrmSimulation.cpp' \
  ! -name 'SimulationParameters.cpp' ! -name 'ctransmitdata.cpp' \
  ! -name 'AudioSourceEncoder.cpp' ! -name 'DataEncoder.cpp' \
  ! -name 'DABMOT.cpp' ! -name 'MOTSlideShow.cpp' ! -name 'epgutil.cpp' \
  ! -name 'Scheduler.cpp' ! -name 'ReceptLog.cpp' \
  ! -name 'LogPrint.cpp' \
  ! -name 'AudioInputFactory.cpp' ! -name 'darkmode.cpp' \
  ! -name 'SoundInInterfaceComposite.cpp' \
  ! -name 'ChannelSimulation.cpp' ! -name 'SDCTransmit.cpp' \
  ! -name 'aac_codec.cpp' ! -name 'ffmpeg_aac_codec.cpp' \
  ! -name 'fdk_aac_codec.cpp' \
  ! -name 'opus_codec.cpp' \
  ! -name 'libxaac_codec.cpp' ! -name 'TrellisUpdateMMX.cpp' \
  ! -name 'AMDemodulation.cpp' ! -name 'AMSSDemodulation.cpp' \
  ! -name 'reverb.cpp' ! -name 'caudioreverb.cpp' \
  ! -name 'spectrumanalyser.cpp' \
  ! -name 'InputResample.cpp' \
  ! -name 'TrellisUpdateSSE2.cpp' ! -name 'audiofilein.cpp' \
  ! -name 'drm_portaudio.cpp' ! -name 'drm_pulseaudio.cpp' \
  ! -name 'drm_soapySDR.cpp' ! -name 'soundnull.cpp' \
  ! -name 'pa_ringbuffer.c' ! -name 'PacketSocketHTTP.cpp' \
  ! -name 'PacketSocket.cpp' ! -name 'PacketSinkFile.cpp' \
  ! -name 'PacketSourceFile.cpp' ! -path '*/MDI/*' \
  ! -name 'Hamlib.cpp' ! -name 'Experiment.cpp')
DREAM_SOURCES += $(ROOT_DIR)/mcu-pilot/components/dream_rx/dream_esp32.cpp
ifeq ($(AAC_BACKEND),ffmpeg)
DREAM_SOURCES += $(DREAM_DIR)/sourcedecoders/ffmpeg_aac_codec.cpp
else
DREAM_SOURCES += $(DREAM_DIR)/sourcedecoders/fdk_aac_codec.cpp
endif
DREAM_CPP_SOURCES := $(filter %.cpp,$(DREAM_SOURCES))
DREAM_C_SOURCES := $(filter %.c,$(DREAM_SOURCES))
DREAM_CPP_OBJECTS := $(patsubst $(ROOT_DIR)/%,$(BUILD_DIR)/dream/%.o,$(DREAM_CPP_SOURCES))
DREAM_C_OBJECTS := $(patsubst $(ROOT_DIR)/%,$(BUILD_DIR)/dream/%.o,$(DREAM_C_SOURCES))
DREAM_OBJECTS := $(DREAM_CPP_OBJECTS) $(DREAM_C_OBJECTS)

FDK_MODULES := libAACdec libArithCoding libDRCdec libMpegTPDec \
  libPCMutils libSACdec libSBRdec libFDK libSYS
FDK_SOURCES := $(foreach module,$(FDK_MODULES),$(wildcard $(FDK_DIR)/$(module)/src/*.cpp))
FDK_SOURCES := $(filter-out $(FDK_DIR)/libMpegTPDec/src/tpdec_adif.cpp \
  $(FDK_DIR)/libMpegTPDec/src/tpdec_adts.cpp \
  $(FDK_DIR)/libMpegTPDec/src/tpdec_latm.cpp,$(FDK_SOURCES))
FDK_SOURCES += $(FDK_PORT)/src/fdk_ch32_transport_stubs.cpp
FDK_OBJECTS := $(patsubst $(FDK_DIR)/%.cpp,$(BUILD_DIR)/fdk/%.o,$(FDK_SOURCES))
ifeq ($(AAC_BACKEND),ffmpeg)
CODEC_ARCHIVES := $(FFMPEG_CH32_BUILD)/libavcodec/libavcodec.a \
  $(FFMPEG_CH32_BUILD)/libavutil/libavutil.a
else
CODEC_ARCHIVES := $(BUILD_DIR)/libfdk-decoder.a
endif

# Execute the identical embedded source selection on the build host while
# retaining the CH32 phase handoff and fixed FDK arenas.  The host's 64-bit
# object layout makes this a deliberately conservative live-allocation proof;
# the linker remains authoritative for static storage and flash.
NATIVE_DIR := $(BUILD_DIR)/native-profile
NATIVE_DREAM_CPP_OBJECTS := $(patsubst $(ROOT_DIR)/%,$(NATIVE_DIR)/dream/%.o,$(DREAM_CPP_SOURCES))
NATIVE_DREAM_C_OBJECTS := $(patsubst $(ROOT_DIR)/%,$(NATIVE_DIR)/dream/%.o,$(DREAM_C_SOURCES))
# Apple's linker resolves references before dead-stripping unused desktop
# receiver/transmitter methods. Supply those otherwise-dead definitions only
# to the native proof; the CH32 ELF continues to exclude both objects.
NATIVE_HOST_SUPPORT_SOURCES := $(DREAM_DIR)/AMDemodulation.cpp \
  $(DREAM_DIR)/SDC/SDCTransmit.cpp
NATIVE_HOST_SUPPORT_OBJECTS := $(patsubst $(ROOT_DIR)/%,$(NATIVE_DIR)/dream/%.o,$(NATIVE_HOST_SUPPORT_SOURCES))
NATIVE_DREAM_OBJECTS := $(NATIVE_DREAM_CPP_OBJECTS) $(NATIVE_DREAM_C_OBJECTS) \
  $(NATIVE_HOST_SUPPORT_OBJECTS)
NATIVE_FDK_OBJECTS := $(patsubst $(FDK_DIR)/%.cpp,$(NATIVE_DIR)/fdk/%.o,$(FDK_SOURCES))
ifeq ($(AAC_BACKEND),ffmpeg)
NATIVE_IQ_CODEC_OBJECTS := $(FFMPEG_CH32_HOST_BUILD)/libavcodec/libavcodec.a \
  $(FFMPEG_CH32_HOST_BUILD)/libavutil/libavutil.a
else
NATIVE_IQ_CODEC_OBJECTS := $(NATIVE_FDK_OBJECTS)
endif
NATIVE_CPPFLAGS := -O2 -g -ffunction-sections -fdata-sections \
  -fno-omit-frame-pointer -MMD -MP -Wall -Wextra -Wno-unused-parameter \
  -Wno-sign-compare -Wno-missing-field-initializers
NATIVE_CXXFLAGS := $(NATIVE_CPPFLAGS) -std=gnu++11 -Wno-deprecated-copy -fno-exceptions -fno-rtti \
  -fno-threadsafe-statics
NATIVE_CFLAGS := $(NATIVE_CPPFLAGS) -std=gnu11
NATIVE_LDFLAGS ?=
HOST_OS := $(shell uname -s)
NATIVE_DEAD_STRIP_FLAG ?= -Wl,$(if $(filter Darwin,$(HOST_OS)),-dead_strip,--gc-sections)
NATIVE_DEFS := $(DREAM_DEFS) -DDREAM_CH32_NATIVE_PROFILE=1 \
  -DDREAM_CH32_ALLOCATOR_MAX_SITES=256

PLATFORM_C := $(EVT_DIR)/EXAM/SRC/Debug/debug.c \
  $(EVT_DIR)/EXAM/SRC/Core/core_riscv.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_adc.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_dma.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_gpio.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_iwdg.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_rcc.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_spi.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_tim.c \
  $(EVT_DIR)/EXAM/SRC/Peripheral/src/ch32h417_usart.c \
  $(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User/system_ch32h417.c
PLATFORM_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/platform/%.o,$(notdir $(PLATFORM_C)))
STARTUP := $(BUILD_DIR)/platform/startup_ch32h417_v5f.o
HARNESS := $(BUILD_DIR)/platform/main.o
ALLOCATOR := $(BUILD_DIR)/platform/fdk_ch32_allocator.o
DREAM_ALLOCATOR := $(BUILD_DIR)/platform/dream_ch32_allocator.o
OVERLAY := $(BUILD_DIR)/platform/dream_ch32_overlay.o
COMPLEX_RUNTIME := $(BUILD_DIR)/platform/dream_ch32_complex.o
INFLATE := $(BUILD_DIR)/platform/tiny_inflate.o
STDIO_SHIM := $(BUILD_DIR)/platform/dream_ch32_stdio.o
AUDIO_IO := $(BUILD_DIR)/platform/dream_ch32_audio_io.o
RF_DDC := $(BUILD_DIR)/platform/dream_ch32_rf_ddc.o
LIVE_RF_VARIANT := $(RF_INPUT_MODE)-adc$(LIVE_RF_ADC_SAMPLE_RATE)-stride$(LIVE_RF_INPUT_STRIDE)-cic$(LIVE_RF_CIC_DECIMATION)-$(if $(filter 1,$(LIVE_RF_PREFILTER_8X)),notch13,raw)-bank$(LIVE_RF_DMA_BLOCK_SAMPLES)-gain$(LIVE_RF_CIC_GAIN_SHIFT)p$(LIVE_RF_POST_GAIN_SHIFT)-$(LIVE_RF_NCO_STYLE)-nco-$(if $(filter 1,$(LIVE_RF_SHORT_NARROW)),short55,full79)-$(if $(filter 1,$(LIVE_RF_TRIM_RESAMPLER)),trim27,full39)-$(if $(filter 1,$(LIVE_RF_PROFILE)),profile,plain)
LIVE_RF_DDC := $(BUILD_DIR)/platform/dream_ch32_rf_ddc_live_$(LIVE_RF_VARIANT).o
LIVE_USB := $(BUILD_DIR)/platform/dream_ch32_live_usb.o
USB_FIXTURE_DIR := $(ROOT_DIR)/mcu-pilot/ch32h417-usb-fixture
# The monolithic receiver's V3F only starts V5F and enters STOP mode.
V3F_BOOT_CROSS_COMPILE ?= $(CROSS_COMPILE)
V3F_BOOT_BUILD_DIR := $(BUILD_DIR)/v3f-bootstrap
USB_CDC_DIR := $(EVT_DIR)/EXAM/USBFS/DEVICE/SimulateCDC
USB_INCLUDES := -I$(USB_CDC_DIR)/Common -I$(USB_CDC_DIR)/V5F/User \
  -I$(EVT_DIR)/EXAM/SRC/Core -I$(EVT_DIR)/EXAM/SRC/Peripheral/inc \
  -I$(EVT_DIR)/EXAM/SRC/Debug
USB_CONTROL_OBJECTS := $(BUILD_DIR)/fixture/uart_shim.o \
  $(BUILD_DIR)/fixture/usb_device.o \
  $(BUILD_DIR)/fixture/usb_isr.o $(BUILD_DIR)/fixture/usb_desc.o
IQ_FIXTURE_OBJECTS := $(BUILD_DIR)/fixture/iq_fixture_main.o \
  $(USB_CONTROL_OBJECTS)
ifeq ($(AAC_BACKEND),ffmpeg)
IQ_FIXTURE_OBJECTS += $(RF_DDC)
endif

.PHONY: all clean size report analyze audit verify allocator-test runtime-test \
  rf-ddc-test rf-ddc-split-test rf-ddc-split-test-hp8 \
  rf-ddc-test-fast rf-ddc-test-fast-4m \
  rf-ddc-test-4m rf-ddc-test-2m rf-ddc-test-2m-hp2 rf-ddc-test-2m-hp8 rf-ddc-test-2m-preselected \
  rf-ddc-test-2m-fast-preselected \
  rf-ddc-test-2p5m \
  rf-ddc-headroom-test rf-ddc-headroom-test-2m-hp2 \
  rf-ddc-headroom-test-2m-hp8 bandwidth-budget \
  journaline-cache-test xhe-pcm-test stdio-formatter-test \
  iq-wav-hash iq-fixture iq-fixture-ffmpeg live-image live-image-ffmpeg \
  ffmpeg-xhe-minimal ffmpeg-ch32-minimal xhe-decoder-benchmark xhe-pune-parity \
  xhe-pune-concealment memory-profile \
  memory-profile-run memory-lifecycle-run memory-reacquisition-run \
  memory-soak-run soak sanitizer-run sanitize-linux force-reacquisition-iq \
  warnings-clang analyze-clang tidy tidy-tool-check fuzz fuzz-smoke \
  analysis-all analyzer-baseline-update warnings-native-compile
all: $(BUILD_DIR)/dream-ch32h417-v5f.bin report audit

.PHONY: usb-audio-test
usb-audio-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=c++11 -Wall -Wextra -I$(PORT_DIR)/include \
	  $(PORT_DIR)/tests/usb_audio_packets.cpp -o $(BUILD_DIR)/usb-audio-packets
	python3 $(PORT_DIR)/tests/usb_audio_capture_test.py $(BUILD_DIR)/usb-audio-packets

stdio-formatter-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=c++11 -fsanitize=address,undefined \
	  -fno-omit-frame-pointer $(PORT_DIR)/tests/stdio_formatter_test.cpp \
	  $(PORT_DIR)/src/dream_ch32_stdio.cpp -o $(BUILD_DIR)/stdio-formatter-test
	$(BUILD_DIR)/stdio-formatter-test

$(DREAM_CPP_OBJECTS): $(BUILD_DIR)/dream/%.o: $(ROOT_DIR)/% $(PORT_DIR)/Makefile $(BUILD_DIR)/.v3f_ddc_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) $(CODEC_ITCM_DEFS) $(DREAM_INCLUDES) $(FDK_INCLUDES) \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),-I$(FFMPEG_CH32_BUILD) -I$(FFMPEG_SRC),) -c $< -o $@
ifeq ($(AAC_BACKEND),ffmpeg)
$(BUILD_DIR)/dream/dream-2.3/src/sourcedecoders/ffmpeg_aac_codec.cpp.o: \
    $(FFMPEG_CH32_BUILD)/config.h
endif

$(DREAM_C_OBJECTS): $(BUILD_DIR)/dream/%.o: $(ROOT_DIR)/% $(PORT_DIR)/Makefile $(BUILD_DIR)/.v3f_ddc_mode
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DREAM_DEFS) $(DREAM_INCLUDES) -c $< -o $@

$(BUILD_DIR)/fdk/%.o: $(FDK_DIR)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(COMMON_FLAGS) -std=gnu++11 -fno-exceptions -fno-rtti \
	  -fno-use-cxa-atexit -fno-threadsafe-statics $(FDK_DEFS) \
	  $(FDK_INCLUDES) -c $< -o $@

$(BUILD_DIR)/libfdk-decoder.a: $(FDK_OBJECTS)
	@mkdir -p $(@D)
	$(RM) $@
	$(AR) rcs $@ $^

$(NATIVE_DREAM_CPP_OBJECTS): $(NATIVE_DIR)/dream/%.o: $(ROOT_DIR)/% $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(NATIVE_DEFS) $(DREAM_INCLUDES) \
	  $(FDK_INCLUDES) $(if $(filter ffmpeg,$(AAC_BACKEND)),\
	  -I$(FFMPEG_CH32_HOST_BUILD) -I$(FFMPEG_SRC),) -c $< -o $@
ifeq ($(AAC_BACKEND),ffmpeg)
$(NATIVE_DIR)/dream/dream-2.3/src/sourcedecoders/ffmpeg_aac_codec.cpp.o: \
    $(FFMPEG_CH32_HOST_BUILD)/config.h
endif

$(NATIVE_HOST_SUPPORT_OBJECTS): $(NATIVE_DIR)/dream/%.o: $(ROOT_DIR)/% $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CPPFLAGS) -std=gnu++11 $(NATIVE_DEFS) $(DREAM_INCLUDES) \
	  $(FDK_INCLUDES) -c $< -o $@

$(NATIVE_DREAM_C_OBJECTS): $(NATIVE_DIR)/dream/%.o: $(ROOT_DIR)/% $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CC_FOR_BUILD) $(NATIVE_CFLAGS) $(NATIVE_DEFS) $(DREAM_INCLUDES) \
	  -c $< -o $@

$(NATIVE_DIR)/fdk/%.o: $(FDK_DIR)/%.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FDK_DEFS) $(FDK_INCLUDES) \
	  -c $< -o $@

$(NATIVE_DIR)/libfdk-decoder.a: $(NATIVE_FDK_OBJECTS)
	@mkdir -p $(@D)
	$(RM) $@
	ar rcs $@ $^

$(NATIVE_DIR)/dream_ch32_allocator.o: $(PORT_DIR)/src/dream_ch32_allocator.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) \
	  -DDREAM_CH32_ALLOCATOR_MAX_SITES=256 -I$(PORT_DIR)/include -c $< -o $@

$(NATIVE_DIR)/fdk_ch32_allocator.o: $(FDK_PORT)/src/fdk_ch32_allocator.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FDK_DEFS) \
	  -DFDK_CH32_ALLOCATOR_PROFILE=1 \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/fdk_ch32_decoder.o: $(FDK_PORT)/src/fdk_ch32_decoder.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FDK_DEFS) $(FDK_INCLUDES) \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/fdk_xhe_pcm_hash_test.o: $(PORT_DIR)/tests/fdk_xhe_pcm_hash_test.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FDK_DEFS) $(FDK_INCLUDES) \
	  -DFDK_CH32_ALLOCATOR_PROFILE=1 \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/fdk-xhe-pcm-hash-test: $(NATIVE_FDK_OBJECTS) \
    $(NATIVE_DIR)/fdk_ch32_allocator.o $(NATIVE_DIR)/fdk_ch32_decoder.o \
    $(NATIVE_DIR)/fdk_xhe_pcm_hash_test.o
	$(CXX_FOR_BUILD) $(NATIVE_LDFLAGS) $^ -lm -o $@

XHE_RAW ?= $(ROOT_DIR)/mcu-pilot/assets/sintel_24kbps.raw
XHE_SIZES ?= $(ROOT_DIR)/mcu-pilot/assets/sintel_24kbps.sizes
XHE_CONFIG_BYTES ?= 24
XHE_FDK_HASH ?= ea672b8f0a83bcbc
XHE_MODE ?=
xhe-pcm-test: $(NATIVE_DIR)/fdk-xhe-pcm-hash-test
	$< $(XHE_RAW) $(XHE_SIZES)

FFMPEG_BUILD ?= /tmp/dream-ffmpeg-xhe-build
FFMPEG_SCALAR ?= 0
FFMPEG_JOBS ?= 8
FFMPEG_JOB_FLAGS = $(if $(filter --jobserver-auth=% --jobserver-fds=%,$(MAKEFLAGS)),,-j$(FFMPEG_JOBS))
FFMPEG_HOST_EXTRA_CFLAGS ?= -O3
FFMPEG_HOST_SANITIZE ?= 0
FFMPEG_SANITIZER_LIST := address,undefined
FFMPEG_HOST_SANITIZE_FLAGS := $(if $(filter 1,$(FFMPEG_HOST_SANITIZE)),-fsanitize=$(FFMPEG_SANITIZER_LIST) -fno-omit-frame-pointer,)
FFMPEG_XHE_LIBS := $(FFMPEG_BUILD)/libavcodec/libavcodec.a \
  $(FFMPEG_BUILD)/libavutil/libavutil.a
# Source-only AAC repairs must invalidate the outer wrapper stamp too;
# FFmpeg's own make then rebuilds the affected objects incrementally.
FFMPEG_AAC_SOURCES := $(wildcard $(FFMPEG_SRC)/libavcodec/aac/*.[ch] \
  $(FFMPEG_SRC)/libavcodec/aac*.[ch] $(FFMPEG_SRC)/libavcodec/sbr*.[ch] \
  $(FFMPEG_SRC)/libavutil/*.[ch])
FFMPEG_XHE_SYSTEM_LIBS := $(if $(filter Darwin,$(HOST_OS)),\
  -framework CoreFoundation -framework CoreVideo -framework CoreMedia,) \
  -pthread -lm
FFMPEG_DARWIN_ARCHIVE_TOOLS := $(if $(filter Darwin,$(HOST_OS)),\
  --ar="$(shell xcrun --find ar)" --ranlib="$(shell xcrun --find ranlib)" \
  --nm="$(shell xcrun --find nm)",)

ffmpeg-xhe-minimal:
	@mkdir -p $(FFMPEG_BUILD)
	cd $(FFMPEG_BUILD) && $(FFMPEG_SRC)/configure \
	  $(FFMPEG_DARWIN_ARCHIVE_TOOLS) \
	  --disable-everything --enable-decoder=aac --disable-programs \
	  --disable-doc --disable-network --disable-autodetect --disable-debug \
	  --disable-avdevice --disable-avformat --disable-avfilter \
	  --disable-swresample --disable-swscale --enable-static --disable-shared \
	  $(if $(filter 1,$(FFMPEG_SCALAR)),--disable-asm,) \
	  --extra-cflags="$(FFMPEG_HOST_EXTRA_CFLAGS)"
	$(MAKE) -C $(FFMPEG_BUILD) $(FFMPEG_JOB_FLAGS)

# Build the exact scalar AAC library separately from the host oracle. The
# iq-fixture-ffmpeg target links it with the CH32-specific memory map below.
$(FFMPEG_CH32_BUILD)/config.h: $(PORT_DIR)/ffmpeg/configure-ch32h417.sh \
    $(FFMPEG_SRC)/configure
	@mkdir -p $(FFMPEG_CH32_BUILD)
	FFMPEG_CH32_EXTRA_CFLAGS='$(FFMPEG_CH32_EXTRA_CFLAGS) $(FFMPEG_ITCM_FLAGS)' \
	  sh $(PORT_DIR)/ffmpeg/configure-ch32h417.sh \
	  $(FFMPEG_SRC) $(FFMPEG_CH32_BUILD) $(CROSS_COMPILE) '$(OPT_FLAGS)' \
	  '$(ARCH_FLAGS)' '$(LIBC_SPECS)'

$(FFMPEG_CH32_BUILD)/.built: $(FFMPEG_CH32_BUILD)/config.h $(FFMPEG_AAC_SOURCES) \
    $(PORT_DIR)/tests/ffmpeg_mcu_layout_test.c \
    $(PORT_DIR)/include/dream_ch32_ffmpeg_storage.h
	$(MAKE) -C $(FFMPEG_CH32_BUILD) $(FFMPEG_JOB_FLAGS) \
	  libavcodec/libavcodec.a libavutil/libavutil.a
	$(CC) $(ARCH_FLAGS) $(LIBC_SPECS) -fno-short-enums -std=c17 \
	  -DFFMPEG_MCU_SMALL_TX=1 -DFFMPEG_MCU_DRM_MONO=1 \
	  -DFFMPEG_MCU_FAST_FDNS=1 -DFFMPEG_MCU_FAST_TCX_ROTATION=1 \
	  -DFFMPEG_MCU_FAST_ACELP_GAIN=1 $(FFMPEG_ITCM_FLAGS) $(CODEC_ITCM_DEFS) \
	  -I$(FFMPEG_CH32_BUILD) \
	  -I$(FFMPEG_SRC) -I$(PORT_DIR)/include -fsyntax-only \
	  $(PORT_DIR)/tests/ffmpeg_mcu_layout_test.c
	@touch $@

$(FFMPEG_CH32_BUILD)/libavcodec/libavcodec.a \
$(FFMPEG_CH32_BUILD)/libavutil/libavutil.a: $(FFMPEG_CH32_BUILD)/.built
	@test -f $@
	@touch $@
# Recursive make changes these files after the parent cached their mtimes.
# An explicit recipe refreshes them in this invocation, ensuring firmware
# relinks immediately rather than packaging the previous ELF once more.

ffmpeg-ch32-minimal: $(FFMPEG_CH32_BUILD)/libavcodec/libavcodec.a \
    $(FFMPEG_CH32_BUILD)/libavutil/libavutil.a

# The board profile must open 4:1 DRM and decode real mono AUs. Linking its
# mono layout also exposes accidental second-channel writes after rebases.
.PHONY: ffmpeg-drm-test
ffmpeg-drm-test: $(FFMPEG_CH32_HOST_BUILD)/libavcodec/libavcodec.a \
    $(FFMPEG_CH32_HOST_BUILD)/libavutil/libavutil.a
	@mkdir -p $(NATIVE_DIR)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FFMPEG_HOST_SANITIZE_FLAGS) -I$(FFMPEG_SRC) -I$(FFMPEG_CH32_HOST_BUILD) \
	  $(PORT_DIR)/tests/ffmpeg_drm_decode_test.cpp $(PORT_DIR)/tests/ffmpeg_mcu_sbr_host.cpp \
	  $^ $(NATIVE_LDFLAGS) $(FFMPEG_HOST_SANITIZE_FLAGS) -pthread -lm -o $(NATIVE_DIR)/ffmpeg-drm-test
	$(NATIVE_DIR)/ffmpeg-drm-test $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.raw \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.sizes

.PHONY: ffmpeg-drm-test-sanitize
ffmpeg-drm-test-sanitize:
	$(MAKE) ffmpeg-drm-test FFMPEG_HOST_SANITIZE=1 \
	  FFMPEG_CH32_HOST_BUILD=$(BUILD_DIR)/ffmpeg-host-sanitize

$(FFMPEG_CH32_HOST_BUILD)/config.h: $(PORT_DIR)/ffmpeg/configure-host-oracle.sh \
    $(FFMPEG_SRC)/configure
	@mkdir -p $(FFMPEG_CH32_HOST_BUILD)
	FFMPEG_HOST_PROFILE_FLAGS='$(FFMPEG_HOST_PROFILE_FLAGS) $(FFMPEG_QMF_FLAGS)' \
	  FFMPEG_HOST_SANITIZE=$(FFMPEG_HOST_SANITIZE) sh $(PORT_DIR)/ffmpeg/configure-host-oracle.sh \
	  $(FFMPEG_SRC) $(FFMPEG_CH32_HOST_BUILD) \
	  $(FFMPEG_DARWIN_ARCHIVE_TOOLS)

$(FFMPEG_CH32_HOST_BUILD)/.built: $(FFMPEG_CH32_HOST_BUILD)/config.h $(FFMPEG_AAC_SOURCES)
	$(MAKE) -C $(FFMPEG_CH32_HOST_BUILD) $(FFMPEG_JOB_FLAGS) \
	  libavcodec/libavcodec.a libavutil/libavutil.a
	@touch $@

$(FFMPEG_CH32_HOST_BUILD)/libavcodec/libavcodec.a \
$(FFMPEG_CH32_HOST_BUILD)/libavutil/libavutil.a: $(FFMPEG_CH32_HOST_BUILD)/.built
	@test -f $@
	@touch $@

$(NATIVE_DIR)/xhe_decoder_benchmark.o: $(PORT_DIR)/tests/xhe_decoder_benchmark.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(FDK_DEFS) $(FDK_INCLUDES) \
	  -I$(FDK_PORT)/include -I$(DREAM_DIR) -I$(FFMPEG_SRC) -I$(FFMPEG_BUILD) \
	  -c $< -o $@

$(NATIVE_DIR)/xhe-decoder-benchmark: $(NATIVE_FDK_OBJECTS) \
    $(NATIVE_DIR)/fdk_ch32_allocator.o $(NATIVE_DIR)/fdk_ch32_decoder.o \
    $(NATIVE_DIR)/xhe_decoder_benchmark.o $(FFMPEG_XHE_LIBS)
	$(CXX_FOR_BUILD) $(NATIVE_LDFLAGS) $(NATIVE_FDK_OBJECTS) \
	  $(NATIVE_DIR)/fdk_ch32_allocator.o $(NATIVE_DIR)/fdk_ch32_decoder.o \
	  $(NATIVE_DIR)/xhe_decoder_benchmark.o $(FFMPEG_XHE_LIBS) \
	  $(FFMPEG_XHE_SYSTEM_LIBS) -o $@

xhe-decoder-benchmark: $(NATIVE_DIR)/xhe-decoder-benchmark
	$< $(XHE_RAW) $(XHE_SIZES) $(or $(RUNS),5) \
	  $(XHE_CONFIG_BYTES) $(XHE_FDK_HASH) $(XHE_MODE)

# Short mono DRM/eSBR oracle captured from the checked-in 778 kHz IQ recording.
# The explicit seven-byte FDK configuration is Dream's complete type-9 entity;
# FFmpeg consumes the canonical nine-byte AudioSpecificConfig in the fixture.
xhe-pune-parity: $(NATIVE_DIR)/xhe-decoder-benchmark
	XHE_BENCH_FDK_CONFIG_HEX=c580e32aea0000 $< \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.raw \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.sizes \
	  $(or $(RUNS),1) 9 8df14c2975496393

# A single flipped bit in AU 21 produces a syntactically valid but out-of-range
# SBR envelope. FDK conceals it; an unconstrained FFmpeg decoder saturates.
xhe-pune-concealment: $(NATIVE_DIR)/xhe-decoder-benchmark
	XHE_BENCH_FDK_CONFIG_HEX=c580e32aea0000 \
	XHE_BENCH_CORRUPT_AU=21 XHE_BENCH_XOR_OFFSET=64 \
	XHE_BENCH_XOR_MASK=0x08 XHE_BENCH_RECOVERY=1 \
	XHE_BENCH_REQUIRE_NO_CLIPPING=1 $< \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.raw \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.sizes \
	  $(or $(RUNS),1) 9 0

# Differential corruption campaign: FDK is the behavioral oracle and both
# decoders must retain frame geometry, bounded PCM, and prompt recovery.
xhe-pune-fuzz: $(NATIVE_DIR)/xhe-decoder-benchmark
	XHE_BENCH_FDK_CONFIG_HEX=c580e32aea0000 \
	XHE_BENCH_FUZZ_CASES=$(or $(CASES),1000) \
	XHE_BENCH_FUZZ_MODE=$(or $(FUZZ_MODE),mixed) \
	XHE_BENCH_FUZZ_SEED=$(or $(SEED),0x44524d5848454141) $< \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.raw \
	  $(ROOT_DIR)/mcu-pilot/assets/pune_xhe_32k.sizes 1 9 0

$(NATIVE_DIR)/dream_ch32_native_profile.o: $(PORT_DIR)/src/dream_ch32_native_profile.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) -I$(PORT_DIR)/include \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/dream_ch32_stdio.o: $(PORT_DIR)/src/dream_ch32_stdio.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) -c $< -o $@

$(NATIVE_DIR)/native_memory_profile_main.o: $(PORT_DIR)/src/native_memory_profile_main.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(DREAM_INCLUDES) \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/streaming_demap_test.o: $(PORT_DIR)/tests/streaming_demap_test.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(NATIVE_DEFS) $(DREAM_INCLUDES) \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/tiny_inflate.o: $(PORT_DIR)/src/tiny_inflate.c
	@mkdir -p $(@D)
	$(CC_FOR_BUILD) $(NATIVE_CFLAGS) -I$(PORT_DIR)/include -c $< -o $@

$(NATIVE_DIR)/dream-memory-profile: $(NATIVE_DREAM_OBJECTS) \
    $(NATIVE_FDK_OBJECTS) \
    $(if $(filter ffmpeg,$(AAC_BACKEND)),$(NATIVE_IQ_CODEC_OBJECTS),) \
    $(NATIVE_DIR)/dream_ch32_allocator.o \
    $(NATIVE_DIR)/fdk_ch32_allocator.o \
    $(NATIVE_DIR)/dream_ch32_native_profile.o \
    $(NATIVE_DIR)/native_memory_profile_main.o \
    $(NATIVE_DIR)/streaming_demap_test.o $(NATIVE_DIR)/tiny_inflate.o \
    $(NATIVE_DIR)/dream_ch32_stdio.o
	$(CXX_FOR_BUILD) $(NATIVE_LDFLAGS) $(NATIVE_DEAD_STRIP_FLAG) $^ \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),$(FFMPEG_XHE_SYSTEM_LIBS),-lm -pthread) -o $@

memory-profile: $(NATIVE_DIR)/dream-memory-profile

$(NATIVE_DIR)/iq_wav_hash_test.o: $(PORT_DIR)/tests/iq_wav_hash_test.cpp
	@mkdir -p $(@D)
	$(CXX_FOR_BUILD) $(NATIVE_CXXFLAGS) $(NATIVE_DEFS) $(DREAM_INCLUDES) \
	  -I$(FDK_PORT)/include -c $< -o $@

$(NATIVE_DIR)/iq-wav-hash: $(NATIVE_DREAM_OBJECTS) \
    $(NATIVE_IQ_CODEC_OBJECTS) $(NATIVE_DIR)/dream_ch32_allocator.o \
    $(NATIVE_DIR)/fdk_ch32_allocator.o \
    $(NATIVE_DIR)/dream_ch32_native_profile.o \
    $(NATIVE_DIR)/iq_wav_hash_test.o \
    $(NATIVE_DIR)/streaming_demap_test.o $(NATIVE_DIR)/tiny_inflate.o \
    $(NATIVE_DIR)/dream_ch32_stdio.o
	$(CXX_FOR_BUILD) $(NATIVE_LDFLAGS) $(NATIVE_DEAD_STRIP_FLAG) $^ \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),$(FFMPEG_XHE_SYSTEM_LIBS),-lm -pthread) -o $@

IQ_WAV ?= $(ROOT_DIR)/android-app/audio_778000Hz_11-31-57_06-09-2026.wav
IQ_HEAP_KIB ?= 268
iq-wav-hash: $(NATIVE_DIR)/iq-wav-hash
	$< $(IQ_WAV) $(IQ_HEAP_KIB)

MEMORY_PROFILE_IQ ?= $(ROOT_DIR)/mcu-pilot/assets/spyserver_778k_48k.cs8
# The 16-byte-aligned LP64 allocator needs a 1 KiB fragmentation allowance.
# Its 32-byte headers still make this stricter than the 180 KiB RV32 arena,
# whose headers are 16 bytes for the same allocation trace.
# The live FFmpeg receiver reserves 296 KiB of shared heap. Allow 4 KiB for
# wider host headers; the FDK profile retains its 180/181 KiB target/host pair.
MEMORY_PROFILE_HEAP_KIB ?= $(if $(filter ffmpeg,$(AAC_BACKEND)),300,181)
memory-profile-run: $(NATIVE_DIR)/dream-memory-profile
	$< $(MEMORY_PROFILE_IQ) $(MEMORY_PROFILE_HEAP_KIB)

MEMORY_LIFECYCLE_CYCLES ?= 32
memory-lifecycle-run: $(NATIVE_DIR)/dream-memory-profile
	$< $(MEMORY_PROFILE_IQ) $(MEMORY_PROFILE_HEAP_KIB) 1073741824 \
	  $(MEMORY_LIFECYCLE_CYCLES)

# Extended restart torture. Each checkpoint is one parseable CSV record and
# the process exits immediately on retained bytes, fragmentation drift,
# allocator corruption, failed allocation, invalid free, or result drift.
MEMORY_SOAK_CYCLES ?= 4096
MEMORY_SOAK_REPORT_EVERY ?= 64
memory-soak-run: $(NATIVE_DIR)/dream-memory-profile
	$< $(MEMORY_PROFILE_IQ) $(MEMORY_PROFILE_HEAP_KIB) 1073741824 \
	  $(MEMORY_SOAK_CYCLES) $(MEMORY_SOAK_REPORT_EVERY)

REACQUISITION_REPEATS ?= 4
REACQUISITION_SAMPLE_LIMIT ?= 1600000
# Reacquisition overlaps many small live blocks. FFmpeg uses the 296/300 KiB
# target/host pair; FDK retains its 180/184 KiB pair.
REACQUISITION_HEAP_KIB ?= $(if $(filter ffmpeg,$(AAC_BACKEND)),300,184)
REACQUISITION_IQ := $(NATIVE_DIR)/spyserver-reacquisition.cs8
$(REACQUISITION_IQ): $(MEMORY_PROFILE_IQ) force-reacquisition-iq
	@mkdir -p $(@D)
	cp $< $@
	@i=1; while test $$i -lt $(REACQUISITION_REPEATS); do \
	  dd if=$< bs=1048576 status=none >> $@; i=$$((i + 1)); done

force-reacquisition-iq:

memory-reacquisition-run: $(NATIVE_DIR)/dream-memory-profile $(REACQUISITION_IQ)
	$(NATIVE_DIR)/dream-memory-profile $(REACQUISITION_IQ) \
	  $(REACQUISITION_HEAP_KIB) $(REACQUISITION_SAMPLE_LIMIT)

soak: xhe-pcm-test memory-reacquisition-run memory-soak-run

# Keep sanitizer objects isolated from the normal native and target builds.
# ASan catches host stack/global/ordinary-memory violations; UBSan catches
# bounds, alignment and invalid object accesses. FDK intentionally expresses
# DSP wraparound with signed shifts/overflow, so those two noisy UB classes are
# excluded while all memory-relevant checks remain enabled. The fixed arenas
# are single ASan globals, so their structural validators remain essential.
SANITIZER_BUILD_DIR ?= $(BUILD_DIR)/sanitizer-memory
SANITIZER_CYCLES ?= 128
SANITIZER_FLAGS := -O1 -g -fsanitize=address,undefined \
  -fno-sanitize=shift,signed-integer-overflow \
  -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -ffunction-sections -fdata-sections -MMD -MP -Wall -Wextra \
  -Wno-unused-parameter -Wno-sign-compare -Wno-deprecated-copy \
  -Wno-missing-field-initializers
sanitizer-run:
	ASAN_OPTIONS=detect_leaks=0:abort_on_error=1:strict_string_checks=1 \
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	$(MAKE) --no-print-directory BUILD_DIR=$(SANITIZER_BUILD_DIR) \
	  NATIVE_CPPFLAGS="$(SANITIZER_FLAGS)" \
	  NATIVE_LDFLAGS="-fsanitize=address,undefined" \
	  MEMORY_LIFECYCLE_CYCLES=$(SANITIZER_CYCLES) \
	  xhe-pcm-test memory-lifecycle-run memory-reacquisition-run

# Linux adds LeakSanitizer to the same end-to-end decode and lifecycle tests.
# Keep it explicit: Apple's compiler exposes ASan but not a usable LSan runtime.
LINUX_SANITIZER_BUILD_DIR ?= $(BUILD_DIR)/sanitizer-linux
LINUX_SANITIZER_FLAGS := -O1 -g -fsanitize=address,undefined,leak \
  -fno-sanitize=shift,signed-integer-overflow \
  -fno-sanitize-recover=all -fno-omit-frame-pointer \
  -ffunction-sections -fdata-sections -MMD -MP -Wall -Wextra \
  -Wno-unused-parameter -Wno-sign-compare -Wno-deprecated-copy \
  -Wno-missing-field-initializers
sanitize-linux:
	@if test "$(HOST_OS)" != Linux; then \
	  echo "sanitize-linux requires a Linux host/runner for LeakSanitizer"; \
	  exit 2; \
	fi
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1 \
	LSAN_OPTIONS=exitcode=23:report_objects=1 \
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	$(MAKE) --no-print-directory BUILD_DIR=$(LINUX_SANITIZER_BUILD_DIR) \
	  CXX_FOR_BUILD=$(CLANGXX) CC_FOR_BUILD=$(CLANG) \
	  NATIVE_CPPFLAGS="$(LINUX_SANITIZER_FLAGS)" \
	  NATIVE_LDFLAGS="-fsanitize=address,undefined,leak" \
	  NATIVE_DEAD_STRIP_FLAG="-Wl,--gc-sections" \
	  MEMORY_LIFECYCLE_CYCLES=$(SANITIZER_CYCLES) \
	  xhe-pcm-test memory-lifecycle-run memory-reacquisition-run

# Host analysis uses the production embedded source graph, not a reduced toy
# build. Each translation unit gets a standalone SARIF report; sarif_gate.py
# merges those reports and rejects diagnostics absent from the reviewed
# baseline. Updating that baseline is deliberately not automatic.
ANALYSIS_DIR ?= $(BUILD_DIR)/analysis
ANALYZER_DIR := $(ANALYSIS_DIR)/clang-analyzer
ANALYZER_BASELINE := $(PORT_DIR)/analysis/clang-analyzer-baseline.json
ANALYZER_GATE := $(PORT_DIR)/tools/sarif_gate.py
ANALYZER_CPP_SOURCES := $(DREAM_CPP_SOURCES) $(FDK_SOURCES) \
  $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
  $(PORT_DIR)/src/dream_ch32_allocator.cpp \
  $(PORT_DIR)/src/dream_ch32_overlay.cpp \
  $(PORT_DIR)/src/dream_ch32_complex.cpp \
  $(PORT_DIR)/src/dream_ch32_stdio.cpp
ANALYZER_C_SOURCES := $(DREAM_C_SOURCES) $(PORT_DIR)/src/tiny_inflate.c
ANALYZER_CPP_REPORTS := $(patsubst $(ROOT_DIR)/%.cpp,$(ANALYZER_DIR)/%.cpp.sarif,$(ANALYZER_CPP_SOURCES))
ANALYZER_C_REPORTS := $(patsubst $(ROOT_DIR)/%.c,$(ANALYZER_DIR)/%.c.sarif,$(ANALYZER_C_SOURCES))
ANALYZER_REPORTS := $(ANALYZER_CPP_REPORTS) $(ANALYZER_C_REPORTS)
ANALYZER_COMMON_FLAGS := -O1 -g -Wall -Wextra \
  -Wno-unused-parameter -Wno-sign-compare -Wno-deprecated-copy \
  -Wno-missing-field-initializers \
  -Xclang -analyzer-disable-checker -Xclang core.BitwiseShift
ANALYZER_INCLUDES := $(DREAM_INCLUDES) $(FDK_INCLUDES) \
  -I$(FDK_PORT)/include $(SDK_INCLUDES)
ANALYZER_DEFS := $(DREAM_DEFS) $(FDK_DEFS) \
  -DDREAM_CH32_ALLOCATOR_MAX_SITES=256 -DCore_V5F=1

$(ANALYZER_CPP_REPORTS): $(ANALYZER_DIR)/%.cpp.sarif: $(ROOT_DIR)/%.cpp $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CLANGXX) --analyze --analyzer-output sarif $(ANALYZER_COMMON_FLAGS) \
	  -std=gnu++11 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
	  $(ANALYZER_DEFS) $(ANALYZER_INCLUDES) $< -o $@

$(ANALYZER_C_REPORTS): $(ANALYZER_DIR)/%.c.sarif: $(ROOT_DIR)/%.c $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CLANG) --analyze --analyzer-output sarif $(ANALYZER_COMMON_FLAGS) \
	  -std=gnu11 $(ANALYZER_DEFS) $(ANALYZER_INCLUDES) $< -o $@

$(ANALYZER_DIR)/checked.sarif: $(ANALYZER_REPORTS) $(ANALYZER_GATE) $(ANALYZER_BASELINE)
	$(PYTHON) $(ANALYZER_GATE) --root $(ROOT_DIR) \
	  --baseline $(ANALYZER_BASELINE) --output $@ $(ANALYZER_REPORTS)

analyze-clang: $(ANALYZER_DIR)/checked.sarif
	@echo "Clang analyzer SARIF: $<"

analyzer-baseline-update: $(ANALYZER_REPORTS) $(ANALYZER_GATE)
	$(PYTHON) $(ANALYZER_GATE) --root $(ROOT_DIR) \
	  --baseline $(ANALYZER_BASELINE) --output $(ANALYZER_DIR)/checked.sarif \
	  --write-baseline $(ANALYZER_REPORTS)

# A second Clang compile catches useful diagnostics that are outside the path-
# sensitive analyzer. Keep this high-signal: FDK's generated constant tables
# alone produce thousands of pedantic/double-promotion messages.
WARNING_BUILD_DIR ?= $(ANALYSIS_DIR)/warnings-clang-high-signal
WARNING_FLAGS := -O2 -g -ffunction-sections -fdata-sections \
	-fno-omit-frame-pointer -MMD -MP -Wall -Wextra -Wformat=2 \
	-Wcast-align -Wnull-dereference \
	-Wimplicit-fallthrough -Werror=return-type -Werror=uninitialized \
	-Werror=format-security -Wno-unused-parameter -Wno-sign-compare \
	-Wno-deprecated-copy -Wno-missing-field-initializers
warnings-native-compile: $(NATIVE_DREAM_OBJECTS) $(NATIVE_FDK_OBJECTS) \
    $(NATIVE_DIR)/dream_ch32_allocator.o $(NATIVE_DIR)/fdk_ch32_allocator.o \
    $(NATIVE_DIR)/fdk_ch32_decoder.o $(NATIVE_DIR)/dream_ch32_native_profile.o \
    $(NATIVE_DIR)/native_memory_profile_main.o $(NATIVE_DIR)/tiny_inflate.o \
    $(NATIVE_DIR)/dream_ch32_stdio.o
	@echo "Native warning compile passed"

warnings-clang:
	$(MAKE) --no-print-directory BUILD_DIR=$(WARNING_BUILD_DIR) \
	  CXX_FOR_BUILD=$(CLANGXX) CC_FOR_BUILD=$(CLANG) \
	  NATIVE_CPPFLAGS="$(WARNING_FLAGS)" warnings-native-compile

# clang-tidy exports one machine-readable fixes file per translation unit.
# This target is intentionally strict about tool presence so CI cannot silently
# claim a tidy pass when the tool is missing.
TIDY_DIR := $(ANALYSIS_DIR)/clang-tidy
TIDY_CONFIG := $(PORT_DIR)/analysis/clang-tidy.yml
TIDY_CPP_REPORTS := $(patsubst $(ROOT_DIR)/%.cpp,$(TIDY_DIR)/%.cpp.yaml,$(ANALYZER_CPP_SOURCES))
TIDY_C_REPORTS := $(patsubst $(ROOT_DIR)/%.c,$(TIDY_DIR)/%.c.yaml,$(ANALYZER_C_SOURCES))
TIDY_REPORTS := $(TIDY_CPP_REPORTS) $(TIDY_C_REPORTS)

tidy-tool-check:
	@if ! command -v $(CLANG_TIDY) >/dev/null 2>&1; then \
	  echo "clang-tidy not found; install LLVM and set CLANG_TIDY=/path/to/clang-tidy"; \
	  exit 2; \
	fi

$(TIDY_CPP_REPORTS): $(TIDY_DIR)/%.cpp.yaml: $(ROOT_DIR)/%.cpp $(TIDY_CONFIG) | tidy-tool-check
	@mkdir -p $(@D)
	$(CLANG_TIDY) $< --config-file=$(TIDY_CONFIG) --export-fixes=$@ -- \
	  -std=gnu++11 -fno-exceptions -fno-rtti -fno-threadsafe-statics \
	  $(ANALYZER_DEFS) $(ANALYZER_INCLUDES)
	@touch $@

$(TIDY_C_REPORTS): $(TIDY_DIR)/%.c.yaml: $(ROOT_DIR)/%.c $(TIDY_CONFIG) | tidy-tool-check
	@mkdir -p $(@D)
	$(CLANG_TIDY) $< --config-file=$(TIDY_CONFIG) --export-fixes=$@ -- \
	  -x c -std=gnu11 $(ANALYZER_DEFS) $(ANALYZER_INCLUDES)
	@touch $@

tidy: $(TIDY_REPORTS)
	@echo "clang-tidy fixes: $(TIDY_DIR)"

# Bound untrusted Journaline and raw-DEFLATE inputs under libFuzzer plus the
# memory-relevant sanitizers. `fuzz` builds the persistent engine; fuzz-smoke
# is deterministic and finite enough for every local/CI analysis run.
FUZZ_DIR := $(ANALYSIS_DIR)/fuzz
FUZZ_FLAGS := -O1 -g -fsanitize=fuzzer-no-link,address,undefined \
  -fno-sanitize=shift,signed-integer-overflow -fno-omit-frame-pointer \
  -fno-exceptions -fno-rtti -std=gnu++11
FUZZ_DEFS := -DDREAM_EMBEDDED_MINIMAL=1 -DDREAM_CH32H417=1 \
  -DDREAM_JOURNALINE_CACHE_BYTES=12288 -DDREAM_JOURNALINE_MAX_OBJECTS=3 \
  -DDREAM_JOURNALINE_STATIC_OBJECTS=3
FUZZ_OBJECTS := $(FUZZ_DIR)/journaline_fuzz.o $(FUZZ_DIR)/newsobject.o \
  $(FUZZ_DIR)/newssvcdec_impl.o $(FUZZ_DIR)/tiny_inflate.o \
  $(FUZZ_DIR)/dream_ch32_allocator.o
FUZZ_SMOKE_OBJECT := $(FUZZ_DIR)/journaline_fuzz_main.o

$(FUZZ_DIR)/journaline_fuzz.o: $(PORT_DIR)/tests/journaline_fuzz.cpp
	@mkdir -p $(@D)
	$(CLANGXX) $(FUZZ_FLAGS) $(FUZZ_DEFS) $(DREAM_INCLUDES) \
	  -I$(PORT_DIR)/include -c $< -o $@

$(FUZZ_DIR)/newsobject.o: $(DREAM_DIR)/datadecoding/journaline/newsobject.cpp
	@mkdir -p $(@D)
	$(CLANGXX) $(FUZZ_FLAGS) $(FUZZ_DEFS) $(DREAM_INCLUDES) -c $< -o $@

$(FUZZ_DIR)/newssvcdec_impl.o: $(DREAM_DIR)/datadecoding/journaline/newssvcdec_impl.cpp
	@mkdir -p $(@D)
	$(CLANGXX) $(FUZZ_FLAGS) $(FUZZ_DEFS) $(DREAM_INCLUDES) -c $< -o $@

$(FUZZ_DIR)/tiny_inflate.o: $(PORT_DIR)/src/tiny_inflate.c
	@mkdir -p $(@D)
	$(CLANG) -O1 -g -fsanitize=fuzzer-no-link,address,undefined \
	  -fno-sanitize=shift,signed-integer-overflow -fno-omit-frame-pointer \
	  -std=gnu11 -I$(PORT_DIR)/include -c $< -o $@

$(FUZZ_DIR)/dream_ch32_allocator.o: $(PORT_DIR)/src/dream_ch32_allocator.cpp
	@mkdir -p $(@D)
	$(CLANGXX) $(FUZZ_FLAGS) -DDREAM_CH32_ALLOCATOR_MAX_SITES=64 \
	  -I$(PORT_DIR)/include -c $< -o $@

$(FUZZ_SMOKE_OBJECT): $(PORT_DIR)/tests/journaline_fuzz_main.cpp
	@mkdir -p $(@D)
	$(CLANGXX) -O1 -g -fsanitize=address,undefined \
	  -fno-sanitize=shift,signed-integer-overflow -fno-omit-frame-pointer \
	  -std=gnu++11 -c $< -o $@

$(FUZZ_DIR)/journaline-fuzz: $(FUZZ_OBJECTS)
	$(CLANGXX) -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize=shift,signed-integer-overflow $^ -o $@

$(FUZZ_DIR)/journaline-fuzz-smoke: $(FUZZ_OBJECTS) $(FUZZ_SMOKE_OBJECT)
	$(CLANGXX) -fsanitize=address,undefined \
	  -fno-sanitize=shift,signed-integer-overflow $^ -o $@

fuzz: $(FUZZ_DIR)/journaline-fuzz
	@echo "Fuzzer: $<"

FUZZ_RUNS ?= 4096
fuzz-smoke: $(FUZZ_DIR)/journaline-fuzz-smoke
	ASAN_OPTIONS=abort_on_error=1:strict_string_checks=1 \
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
	$< $(FUZZ_RUNS)

# Portable default gate. clang-tidy and Linux LSan remain explicit required
# jobs on runners that provide them; neither is silently reported as passing.
analysis-all: warnings-clang analyze-clang sanitizer-run fuzz-smoke
	@echo "Core analysis passed. Also run 'make tidy' and, on Linux, 'make sanitize-linux'."

$(HARNESS): $(PORT_DIR)/src/main.cpp $(BUILD_DIR)/.live_rf_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) $(DREAM_INCLUDES) $(FDK_INCLUDES) \
	  -I$(FDK_PORT)/include $(SDK_INCLUDES) -DCore_V5F=1 \
	  $(LIVE_RF_INPUT_MODE_FLAGS) -DDREAM_CH32_RF_TUNE_HZ=$(RF_TUNE_HZ) -c $< -o $@

$(BUILD_DIR)/fixture/iq_fixture_main.o: $(USB_FIXTURE_DIR)/src/iq_fixture_main.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) $(DREAM_INCLUDES) $(FDK_INCLUDES) \
	  -I$(FDK_PORT)/include $(USB_INCLUDES) -DCore_V5F=1 -c $< -o $@

CH32_SPECTRUM_ADC_PGA ?= 1
CH32_SPECTRUM_ADC_DC_PROBE ?= 0
CH32_SPECTRUM_ADC_CAL_COMPARE ?= 0
CH32_SPECTRUM_ADC_RATE ?= 2000000
.PHONY: spectrum-pga-FORCE
$(BUILD_DIR)/.spectrum_pga_mode: spectrum-pga-FORCE
	@mkdir -p $(@D)
	@printf '%s' '$(CH32_SPECTRUM_ADC_PGA)/$(CH32_SPECTRUM_ADC_DC_PROBE)/$(CH32_SPECTRUM_ADC_CAL_COMPARE)/$(CH32_SPECTRUM_ADC_RATE)' > $@.tmp; \
	  cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp
$(BUILD_DIR)/fixture/adc_spectrum_main.o: $(PORT_DIR)/src/adc_spectrum_main.cpp $(BUILD_DIR)/.spectrum_pga_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(USB_INCLUDES) -DCore_V5F=1 \
	  -DDREAM_CH32_SPECTRUM_ADC_PGA=$(CH32_SPECTRUM_ADC_PGA) \
	  -DDREAM_CH32_SPECTRUM_ADC_RATE=$(CH32_SPECTRUM_ADC_RATE) \
	  -DDREAM_CH32_SPECTRUM_ADC_DC_PROBE=$(CH32_SPECTRUM_ADC_DC_PROBE) \
	  -DDREAM_CH32_SPECTRUM_ADC_CAL_COMPARE=$(CH32_SPECTRUM_ADC_CAL_COMPARE) -c $< -o $@

$(BUILD_DIR)/fixture/uart_shim.o: $(USB_FIXTURE_DIR)/src/uart_shim.c $(BUILD_DIR)/.v3f_ddc_mode
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(USB_INCLUDES) -DCore_V5F=1 \
	  $(if $(filter 1,$(V3F_DDC)),,-DDREAM_CH32_UART_RING_V3_SPARE=1) \
	  -c $< -o $@

$(BUILD_DIR)/fixture/usb_device.o: $(USB_CDC_DIR)/Common/ch32h417_usbfs_device.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(USB_INCLUDES) -DCore_V5F=1 \
	  -DUSBFS_IRQHandler=USBFS_IRQHandler_impl -c $< -o $@

$(BUILD_DIR)/fixture/usb_isr.o: $(USB_FIXTURE_DIR)/src/usb_isr.c $(BUILD_DIR)/.v3f_ddc_mode
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(USB_INCLUDES) $(USB_ITCM_DEFS) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/fixture/usb_desc.o: $(USB_CDC_DIR)/Common/usb_desc.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(USB_INCLUDES) -DCore_V5F=1 -c $< -o $@

.PHONY: msc-iterations-FORCE
$(BUILD_DIR)/.msc_iterations: msc-iterations-FORCE
	@mkdir -p $(@D)
	@printf '%s' '$(MSC_ITERATIONS)/$(FEC_FLOAT)/$(WIDE_DRM)/$(CHANNEL_OPTIMIZATIONS)/$(PILOT_GRID_ROTATION)/$(SLIDING_MODE_SCORE)/$(XHE_PCM_RATE)/$(LIVE_USB_AUDIO_DEFS)' > $@.tmp; \
	  cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp
$(DREAM_OBJECTS) $(NATIVE_DREAM_OBJECTS) $(AUDIO_IO) $(LIVE_USB): $(BUILD_DIR)/.msc_iterations
$(AUDIO_IO): $(PORT_DIR)/src/dream_ch32_audio_io.cpp $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(LIVE_RF_DEFS) $(LIVE_RF_GAIN_DEFS) $(DREAM_DEFS) $(CODEC_ITCM_DEFS) $(DREAM_INCLUDES) $(FDK_INCLUDES) \
	  $(if $(filter 1,$(V3F_DDC)),-DDREAM_CH32_V3F_DDC=1,) \
	  $(if $(filter 0,$(PCM_OUTPUT)),-DDREAM_CH32_NO_DAC_OUTPUT=1,) \
	  -DDREAM_CH32_PCM_I2S=$(PCM_I2S) \
	  -I$(FDK_PORT)/include $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(LIVE_USB): $(PORT_DIR)/src/dream_ch32_live_usb.cpp $(BUILD_DIR)/.v3f_ddc_mode \
    $(PORT_DIR)/include/dream_ch32_usb_audio.h
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_INCLUDES) $(USB_INCLUDES) $(LIVE_USB_AUDIO_DEFS) $(USB_ITCM_DEFS) \
	  $(if $(filter 1,$(V3F_DDC)),-DDREAM_CH32_V3F_DDC=1,) \
	  -DCore_V5F=1 -c $< -o $@

$(RF_DDC): $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp $(BUILD_DIR)/.v3f_ddc_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -DDREAM_CH32_RF_FAST_TABLES=1 \
	  $(if $(filter 1,$(V3F_DDC)),-DDREAM_CH32_RF_SPLIT_TABLES=1,) \
	  -I$(PORT_DIR)/include -c $< -o $@

# Use ITCM for the trimmed resampler table in the centered build.
LIVE_RF_RESAMPLER_FLAGS := $(if $(and $(filter centered-1-ffmpeg,$(RF_INPUT_MODE)-$(LIVE_RF_TRIM_RESAMPLER)-$(AAC_BACKEND)),$(or $(filter 0,$(PCM_OUTPUT)),$(findstring DREAM_CH32_ASYNC_DAC_AUDIO,$(LIVE_USB_AUDIO_DEFS)))),-DDREAM_CH32_RF_RESAMPLER_ITCM=1,$(if $(filter 1,$(V3F_DDC)),,-DDREAM_CH32_RF_RESAMPLER_FLASH=1))
ifneq ($(filter 444444-centered-0 800000-centered-0 1250000-centered-0,$(CENTERED_ADC_RATE)-$(RF_INPUT_MODE)-$(V3F_DDC)),)
LIVE_RF_V5_FAST_FLAGS := -DDREAM_CH32_RF_FIR_HALFWORD_LOADS=1 -DDREAM_CH32_RF_FIR_UNROLL2=1
endif
# The centered 1.25 Msps profile has one five-sample NCO period per CIC output.
ifeq ($(CENTERED_ADC_RATE)-$(RF_INPUT_MODE)-$(V3F_DDC),1250000-centered-0)
LIVE_RF_V5_FAST_FLAGS += -DDREAM_CH32_RF_V5_FAST_CIC5=1
endif
$(LIVE_RF_DDC): $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode $(PORT_DIR)/Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -O3 $(LIVE_RF_DEFS) $(LIVE_RF_GAIN_DEFS) $(LIVE_RF_PROFILE_FLAGS) \
	  $(LIVE_RF_SHORT_NARROW_FLAGS) $(LIVE_RF_TRIM_RESAMPLER_FLAGS) \
	  $(LIVE_RF_V5_FAST_FLAGS) \
	  -DDREAM_CH32_RF_FAST_TABLES=1 \
	  $(LIVE_RF_RESAMPLER_FLAGS) \
	  $(LIVE_RF_NCO_FLAGS) \
	  $(if $(filter 1,$(V3F_DDC)),-DDREAM_CH32_RF_SPLIT_TABLES=1,) \
	  -I$(PORT_DIR)/include -c $< -o $@

$(ALLOCATOR): $(FDK_PORT)/src/fdk_ch32_allocator.cpp
	@mkdir -p $(@D)
	$(CXX) $(COMMON_FLAGS) -std=gnu++11 -fno-exceptions -fno-rtti \
	  $(FDK_DEFS) -I$(FDK_PORT)/include -c $< -o $@

$(DREAM_ALLOCATOR): $(PORT_DIR)/src/dream_ch32_allocator.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -DDREAM_CH32_OVERRIDE_LIBC_ALLOCATOR=1 \
	  -I$(PORT_DIR)/include -c $< -o $@

$(OVERLAY): $(PORT_DIR)/src/dream_ch32_overlay.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) -I$(PORT_DIR)/include -I$(FDK_PORT)/include \
	  -c $< -o $@

$(COMPLEX_RUNTIME): $(PORT_DIR)/src/dream_ch32_complex.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(INFLATE): $(PORT_DIR)/src/tiny_inflate.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -I$(PORT_DIR)/include -c $< -o $@

$(STDIO_SHIM): $(PORT_DIR)/src/dream_ch32_stdio.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/platform/%.o: $(EVT_DIR)/EXAM/SRC/Debug/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/platform/core_riscv.o: $(EVT_DIR)/EXAM/SRC/Core/core_riscv.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/platform/%.o: $(EVT_DIR)/EXAM/SRC/Peripheral/src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/platform/system_ch32h417.o: $(EVT_DIR)/EXAM/RCC/Get_CLK/V5F/User/system_ch32h417.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SDK_INCLUDES) -DCore_V5F=1 -c $< -o $@

$(STARTUP): $(EVT_DIR)/EXAM/SRC/Startup/startup_ch32h417_v5f.S
	@mkdir -p $(@D)
	$(CC) $(COMMON_FLAGS) -DCore_V5F=1 $(ICACHE_FLAGS) -c $< -o $@

# Track the V3F_DDC link mode: the defsym is not visible to make's dependency
# check, so the sentinel forces a relink exactly when the mode flips.
.PHONY: v3f-ddc-mode-FORCE
.PHONY: live-rf-mode-FORCE adc-dma-test
$(BUILD_DIR)/.live_rf_mode: live-rf-mode-FORCE
	@mkdir -p $(@D)
	@printf '%s' '$(LIVE_RF_VARIANT)/$(RF_TUNE_HZ)/$(PCM_OUTPUT)/$(PCM_I2S)' > $@.tmp; \
	  cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp

adc-dma-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra -I$(PORT_DIR)/include \
	  $(PORT_DIR)/tests/adc_dma_test.cpp -o $(BUILD_DIR)/adc-dma-test
	$(BUILD_DIR)/adc-dma-test

$(BUILD_DIR)/.v3f_ddc_mode: v3f-ddc-mode-FORCE
	@mkdir -p $(@D)
	@printf '%s' '$(if $(filter 1,$(V3F_DDC)),v3fddc,mono)$(CODEC_ITCM_SUFFIX)$(USB_ITCM_SUFFIX)' > $@.tmp; \
	  cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp
$(BUILD_DIR)/dream-ch32h417-v5f.elf: $(STARTUP) $(PLATFORM_OBJECTS) \
    $(HARNESS) $(AUDIO_IO) $(LIVE_RF_DDC) $(LIVE_USB) $(USB_CONTROL_OBJECTS) \
    $(ALLOCATOR) $(DREAM_ALLOCATOR) $(OVERLAY) $(COMPLEX_RUNTIME) $(INFLATE) $(STDIO_SHIM) $(DREAM_OBJECTS) \
    $(CODEC_ARCHIVES) $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode
	$(CXX) $(LDFLAGS) -T$(LINKER_SCRIPT) \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),-Xlinker --defsym=DREAM_CH32_FFMPEG_LINK=1,) \
	  $(if $(filter 1,$(V3F_DDC)),-Xlinker --defsym=DREAM_CH32_V3F_DDC_LINK=1,) \
	  -Wl,--undefined=dream_esp32_decode_live_s16_profile \
  -Wl,-Map,$(@:.elf=.map),--cref $(filter-out $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode,$^) -lm -o $@

$(BUILD_DIR)/dream-ch32h417-v5f.bin: $(BUILD_DIR)/dream-ch32h417-v5f.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.elf: $(STARTUP) $(PLATFORM_OBJECTS) \
    $(IQ_FIXTURE_OBJECTS) $(ALLOCATOR) $(DREAM_ALLOCATOR) $(OVERLAY) \
    $(COMPLEX_RUNTIME) $(INFLATE) $(STDIO_SHIM) $(DREAM_OBJECTS) \
    $(CODEC_ARCHIVES) $(LINKER_SCRIPT)
	$(CXX) $(LDFLAGS) -T$(LINKER_SCRIPT) \
	  -Wl,--defsym=DREAM_CH32_IQ_FIXTURE_LINK=1 \
	  $(if $(filter 1,$(V3F_DDC)),-Xlinker --defsym=DREAM_CH32_V3F_DDC_LINK=1,) \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),-Xlinker --defsym=DREAM_CH32_FFMPEG_LINK=1,) \
	  -Wl,-Map,$(@:.elf=.map),--cref $(filter-out $(LINKER_SCRIPT),$^) -lm -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.bin: $(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.elf
	$(OBJCOPY) -O binary $< $@

$(V3F_BOOT_BUILD_DIR)/v3.elf:
	$(MAKE) -C $(USB_FIXTURE_DIR) BUILD_DIR=$(V3F_BOOT_BUILD_DIR) CROSS_COMPILE=$(V3F_BOOT_CROSS_COMPILE) $@

$(BUILD_DIR)/dream-ch32h417-iq-fixture.bin: \
    $(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.bin \
    $(V3F_BOOT_BUILD_DIR)/v3.elf $(PORT_DIR)/Makefile $(PORT_DIR)/tools/package_v3.py
	@if [ "$(AAC_BACKEND)" = ffmpeg ]; then \
	  $(NM) -n $(V3F_BOOT_BUILD_DIR)/v3.elf | awk '\
	    $$3 == "_highcode_vma_end" { code_end = "x" $$1 } \
	    $$3 == "_highcode_vma_end1" { code_end1 = "x" $$1 } \
	    $$3 == "_data_vma" { data_start = "x" $$1 } \
	    $$3 == "_sbss" { bss_start = "x" $$1 } \
	    $$3 == "_ebss" { bss_end = "x" $$1 } \
	    $$3 == "_eusrstack" { stack_end = "x" $$1 } \
	    END { if (!code_end || code_end > "x20101000" || \
	               !code_end1 || code_end1 > "x20101000" || \
	               !data_start || data_start < "x20110000" || \
	               !bss_start || bss_start < "x20110000" || \
	               !bss_end || bss_end > "x2017f800" || \
	               stack_end != "x20180000") exit 1 }' \
	  || { echo "error: V3F image overlaps FFmpeg SBR spare RAM"; exit 1; }; \
	fi
	python3 $(PORT_DIR)/tools/package_v3.py --objdump $(OBJDUMP) --objcopy $(OBJCOPY) \
	  $(V3F_BOOT_BUILD_DIR)/v3.elf $@
	dd if=$(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.bin of=$@ \
	  bs=1 seek=65536 conv=notrunc status=none
	@test "$$(wc -c < $@)" -le 983040 || { echo "error: combined image exceeds 960 KiB flash"; exit 1; }

iq-fixture: $(BUILD_DIR)/dream-ch32h417-iq-fixture.bin
	$(SIZE) $(BUILD_DIR)/dream-ch32h417-v5f-iq-fixture.elf

iq-fixture-ffmpeg:
	$(MAKE) AAC_BACKEND=ffmpeg iq-fixture

# Standalone, finite raw-ADC captures; compatible with the STM32 spectrum host.
.PHONY: spectrum-image
$(BUILD_DIR)/dream-ch32h417-v5f-spectrum.elf: $(STARTUP) $(PLATFORM_OBJECTS) \
    $(BUILD_DIR)/fixture/adc_spectrum_main.o $(USB_CONTROL_OBJECTS) $(LINKER_SCRIPT)
	$(CXX) $(ARCH_FLAGS) -nostartfiles $(LIBC_SPECS) \
	  -Wl,--gc-sections,--defsym=DREAM_CH32_IQ_FIXTURE_LINK=1,--defsym=DREAM_CH32_SPECTRUM_LINK=1 -T$(LINKER_SCRIPT) \
	  -Wl,-Map,$(@:.elf=.map),--cref $(filter-out $(LINKER_SCRIPT),$^) -lm -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-spectrum.bin: $(BUILD_DIR)/dream-ch32h417-v5f-spectrum.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/dream-ch32h417-spectrum.bin: \
    $(BUILD_DIR)/dream-ch32h417-v5f-spectrum.bin $(V3F_BOOT_BUILD_DIR)/v3.elf
	$(PYTHON) $(PORT_DIR)/tools/package_v3.py --objdump $(OBJDUMP) --objcopy $(OBJCOPY) \
	  $(V3F_BOOT_BUILD_DIR)/v3.elf $@
	dd if=$(BUILD_DIR)/dream-ch32h417-v5f-spectrum.bin of=$@ \
	  bs=1 seek=65536 conv=notrunc status=none
	@test "$$(wc -c < $@)" -le 983040

spectrum-image: $(BUILD_DIR)/dream-ch32h417-spectrum.bin
	$(SIZE) $(BUILD_DIR)/dream-ch32h417-v5f-spectrum.elf

# The V3F launcher is deliberately the same dormant bootstrap used by the
# USB fixture.  The V5F payload below is the live ADC/I2S receiver, not the
# IQ-streaming diagnostic, and occupies flash from 0x00010000 onward.
V3F_BOOT_ELF := $(if $(filter 1,$(V3F_DDC)),v3-ddc.elf,v3.elf)
# V3F_DDC=1 uses the lower native RAM_CODE bank without carving the heap.
V3F_CODE_LIMIT := $(if $(filter 1,$(V3F_DDC)),x20103500,x20101000)
V3F_DATA_MIN := $(if $(filter 1,$(V3F_DDC)),x20103500,x20110000)
V3F_DATA_LIMIT := $(if $(filter 1,$(V3F_DDC)),x20104500,x2017f800)
V3F_STACK_END := $(if $(filter 1,$(V3F_DDC)),x20107e00,x20180000)
$(BUILD_DIR)/dream-ch32h417-live.bin: \
    $(BUILD_DIR)/dream-ch32h417-v5f.bin \
    $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) \
    $(PORT_DIR)/Makefile $(PORT_DIR)/tools/package_v3.py \
    $(if $(filter 1,$(V3F_DDC)),v3-ddc-fixture,)
	@$(NM) -n $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) | awk '\
	  $$3 == "_highcode_vma_end" { code_end = "x" $$1 } \
	  $$3 == "_highcode_vma_end1" { code_end1 = "x" $$1 } \
	  $$3 == "_data_vma" { data_start = "x" $$1 } \
	  $$3 == "_sbss" { bss_start = "x" $$1 } \
	  $$3 == "_ebss" { bss_end = "x" $$1 } \
	  $$3 == "_eusrstack" { stack_end = "x" $$1 } \
	  END { if (!code_end || code_end > "$(V3F_CODE_LIMIT)" || \
	             !code_end1 || code_end1 > "$(V3F_CODE_LIMIT)" || \
	             !data_start || data_start < "$(V3F_DATA_MIN)" || \
	             !bss_start || bss_start < "$(V3F_DATA_MIN)" || \
	             !bss_end || bss_end > "$(V3F_DATA_LIMIT)" || \
	             stack_end != "$(V3F_STACK_END)") exit 1 }' \
	  || { echo "error: V3F image overlaps V5F shared spare RAM"; exit 1; }
	python3 $(PORT_DIR)/tools/package_v3.py --objdump $(OBJDUMP) --objcopy $(OBJCOPY) \
	  $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) $@
	dd if=$(BUILD_DIR)/dream-ch32h417-v5f.bin of=$@ \
	  bs=1 seek=65536 conv=notrunc status=none
	@test "$$(wc -c < $@)" -le 983040 || { echo "error: combined image exceeds 960 KiB flash"; exit 1; }

# Build the V3F DDC image first when the split is enabled; the fixture
# Makefile is authoritative for the V3F build. The file rule keeps clean-tree
# live.bin links working; the phony target forces the check.
V3_DDC_MAKE_ARGS = V3_DDC_SAMPLE_RATE=$(LIVE_RF_ADC_SAMPLE_RATE) V3_DDC_BANK_SAMPLES=$(LIVE_RF_DMA_BLOCK_SAMPLES) \
  V3_DDC_INPUT_STRIDE=$(LIVE_RF_INPUT_STRIDE) V3_DDC_CIC_DECIMATION=$(LIVE_RF_CIC_DECIMATION) \
  V3_DDC_TUNE_HZ=$(RF_TUNE_HZ) V3_DDC_PREFILTER_8X=$(LIVE_RF_PREFILTER_8X) \
  V3_DDC_CIC_GAIN_SHIFT=$(LIVE_RF_CIC_GAIN_SHIFT) V3_DDC_POST_GAIN_SHIFT=$(LIVE_RF_POST_GAIN_SHIFT) \
  V3_DDC_TRIM_RESAMPLER=$(LIVE_RF_TRIM_RESAMPLER)

$(V3F_BOOT_BUILD_DIR)/v3-ddc.elf:
	$(MAKE) -C $(USB_FIXTURE_DIR) BUILD_DIR=$(V3F_BOOT_BUILD_DIR) v3-ddc-elf CROSS_COMPILE=$(CROSS_COMPILE) \
	  $(V3_DDC_MAKE_ARGS)
.PHONY: v3-ddc-fixture
v3-ddc-fixture:
	$(MAKE) -C $(USB_FIXTURE_DIR) BUILD_DIR=$(V3F_BOOT_BUILD_DIR) v3-ddc-elf CROSS_COMPILE=$(CROSS_COMPILE) \
	  $(V3_DDC_MAKE_ARGS)


live-image: $(BUILD_DIR)/dream-ch32h417-live.bin audit

# Record continuous output of the identical live ADC/DDC path without DREAM.
$(BUILD_DIR)/fixture/iq_capture_main.o: $(PORT_DIR)/src/iq_capture_main.cpp $(BUILD_DIR)/.live_rf_mode
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) $(DREAM_INCLUDES) $(USB_INCLUDES) \
	  -DCore_V5F=1 $(LIVE_RF_INPUT_MODE_FLAGS) -DDREAM_CH32_RF_TUNE_HZ=$(RF_TUNE_HZ) -c $< -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-iq-capture.elf: $(STARTUP) $(PLATFORM_OBJECTS) \
    $(BUILD_DIR)/fixture/iq_capture_main.o $(AUDIO_IO) $(LIVE_RF_DDC) $(USB_CONTROL_OBJECTS) \
    $(ALLOCATOR) $(DREAM_ALLOCATOR) $(OVERLAY) $(COMPLEX_RUNTIME) $(INFLATE) $(STDIO_SHIM) $(DREAM_OBJECTS) \
    $(CODEC_ARCHIVES) $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode
	$(CXX) $(LDFLAGS) -T$(LINKER_SCRIPT) \
	  $(if $(filter ffmpeg,$(AAC_BACKEND)),-Xlinker --defsym=DREAM_CH32_FFMPEG_LINK=1,) \
	  $(if $(filter 1,$(V3F_DDC)),-Xlinker --defsym=DREAM_CH32_V3F_DDC_LINK=1,) \
	  -Wl,-Map,$(@:.elf=.map) $(filter-out $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode,$^) -lm -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-iq-capture.bin: $(BUILD_DIR)/dream-ch32h417-v5f-iq-capture.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/dream-ch32h417-iq-capture.bin: $(BUILD_DIR)/dream-ch32h417-v5f-iq-capture.bin \
    $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) $(if $(filter 1,$(V3F_DDC)),v3-ddc-fixture,)
	$(PYTHON) $(PORT_DIR)/tools/package_v3.py --objdump $(OBJDUMP) --objcopy $(OBJCOPY) \
	  $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) $@
	dd if=$(BUILD_DIR)/dream-ch32h417-v5f-iq-capture.bin of=$@ bs=1 seek=65536 conv=notrunc status=none
	@test "$$(wc -c < $@)" -le 983040

.PHONY: iq-capture-image
iq-capture-image: $(BUILD_DIR)/dream-ch32h417-iq-capture.bin

# Hardware transport proof: known stereo PCM while the real ADC/DDC runs.
# Separate image names keep a test waveform out of normal receiver builds.
$(BUILD_DIR)/fixture/usb_audio_test_main.o: $(PORT_DIR)/tests/usb_audio_test_main.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(DREAM_DEFS) $(DREAM_INCLUDES) $(USB_INCLUDES) \
	  -DCore_V5F=1 -c $< -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-usb-audio-test.elf: $(STARTUP) $(PLATFORM_OBJECTS) \
    $(BUILD_DIR)/fixture/usb_audio_test_main.o $(AUDIO_IO) $(LIVE_RF_DDC) $(LIVE_USB) $(USB_CONTROL_OBJECTS) \
    $(ALLOCATOR) $(DREAM_ALLOCATOR) $(OVERLAY) $(COMPLEX_RUNTIME) $(INFLATE) $(STDIO_SHIM) $(DREAM_OBJECTS) \
    $(CODEC_ARCHIVES) $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode
	$(CXX) $(LDFLAGS) -T$(LINKER_SCRIPT) \
	  -Xlinker --defsym=DREAM_CH32_FFMPEG_LINK=1 \
	  $(if $(filter 1,$(V3F_DDC)),-Xlinker --defsym=DREAM_CH32_V3F_DDC_LINK=1,) \
	  -Wl,-Map,$(@:.elf=.map) $(filter-out $(LINKER_SCRIPT) $(BUILD_DIR)/.v3f_ddc_mode $(BUILD_DIR)/.live_rf_mode,$^) -lm -o $@

$(BUILD_DIR)/dream-ch32h417-v5f-usb-audio-test.bin: $(BUILD_DIR)/dream-ch32h417-v5f-usb-audio-test.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD_DIR)/dream-ch32h417-usb-audio-test.bin: $(BUILD_DIR)/dream-ch32h417-v5f-usb-audio-test.bin \
    $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) $(if $(filter 1,$(V3F_DDC)),v3-ddc-fixture,)
	$(PYTHON) $(PORT_DIR)/tools/package_v3.py --objdump $(OBJDUMP) --objcopy $(OBJCOPY) \
	  $(V3F_BOOT_BUILD_DIR)/$(V3F_BOOT_ELF) $@
	dd if=$(BUILD_DIR)/dream-ch32h417-v5f-usb-audio-test.bin of=$@ bs=1 seek=65536 conv=notrunc status=none
	@test "$$(wc -c < $@)" -le 983040

.PHONY: usb-audio-test-image
usb-audio-test-image: $(BUILD_DIR)/dream-ch32h417-usb-audio-test.bin

live-image-ffmpeg:
	$(MAKE) AAC_BACKEND=ffmpeg live-image

size: $(BUILD_DIR)/dream-ch32h417-v5f.elf
	$(SIZE) $<

analyze: $(BUILD_DIR)/dream-ch32h417-v5f.elf
	$(ELF_SIZE_ANALYZE) -F -R -H -t $(CROSS_COMPILE) $<

# Audit against the requested profile so missing placement cannot silently
# turn off its own check. The split front end runs on V3F.
ifneq ($(V3F_DDC),1)
ifneq ($(filter $(LIVE_RF_ADC_SAMPLE_RATE),444444 800000 1250000 2222222 2500000),)
MEMORY_AUDIT_FLAGS += --rf-ddc-itcm
endif
endif
ifeq ($(V5F_CODEC_ITCM),1)
MEMORY_AUDIT_FLAGS += --codec-itcm
ifneq ($(filter -DFFMPEG_MCU_ITCM_USAC -DFFMPEG_MCU_ITCM_USAC=%,$(FFMPEG_ITCM_FLAGS) $(FFMPEG_CH32_EXTRA_CFLAGS)),)
MEMORY_AUDIT_FLAGS += --usac-itcm
endif
endif
ifneq ($(USB_ITCM_DEFS),)
MEMORY_AUDIT_FLAGS += --usb-itcm
endif
ifneq ($(filter -DDREAM_CH32_ASYNC_DAC_AUDIO=1,$(LIVE_USB_AUDIO_DEFS)),)
MEMORY_AUDIT_FLAGS += --dac-reserve
endif

audit: $(BUILD_DIR)/dream-ch32h417-v5f.elf
	$(PYTHON) "$(PORT_DIR)/tools/audit_memory.py" --objdump "$(OBJDUMP)" \
	  $(MEMORY_AUDIT_FLAGS) "$<"
ifeq ($(AAC_BACKEND),fdk)
	@if $(NM) -C $< | grep -Eq '__((add|sub|mul|div)(df|sf)3|extendsfdf2|truncdfsf2|fix(df|sf)si|float(si|unssi)(df|sf))'; then \
	  echo "error: software floating-point helper survived"; exit 1; fi
	@if $(NM) $< | grep -Eq ' __udivdi3$$'; then \
	  echo "error: 64-bit division survived the MCU build"; exit 1; fi
endif
	@$(READELF) -h $< | grep -q 'single-float ABI'
	@if $(NM) -C $< | grep -Eq 'CAMDemodulation|AMSS|CWriteIQFile|Reverb::|SpectrumAnalyser|strTable(CIRAFzones|ProgTypCod|LanguageCode)'; then \
	  echo "error: excluded desktop/analog graph survived"; exit 1; fi
ifeq ($(AAC_BACKEND),fdk)
	@if $(AR) t $(BUILD_DIR)/libfdk-decoder.a | grep -Eq '^tpdec_(adif|adts|latm)\.o$$'; then \
	  echo "error: excluded FDK transport parser survived"; exit 1; fi
	@if $(NM) $< | grep -Eq ' [Bb] __sf$$'; then \
	  echo "error: newlib buffered FILE state survived"; exit 1; fi
else
	@$(NM) $< | grep -q ' ff_aac_decoder$$'
	@if $(NM) -C $< | grep -Eq 'FdkAacCodec|aacDecoder_DecodeFrame'; then \
	  echo "error: FDK audio decoder survived the FFmpeg build"; exit 1; fi
endif
	@$(NM) -C $< | grep -q 'CDataDecoder::GetNews'
	@$(NM) $< | grep -q 'NEWS_SVC_DEC_putData'
ifeq ($(AAC_BACKEND),fdk)
	@$(NM) $< | grep -q 'CLatmDemux_ReadStreamMuxConfig'
endif
	@$(NM) $< | grep -q 'dream_ch32_acquisition_overlay_begin'
	@$(NM) $< | grep -q 'dream_ch32_audio_io_iq_source'
ifeq ($(V3F_DDC),1)
	@$(NM) $< | grep -q 'dream_ch32_rf_ddc_channel_filter'
	@if $(NM) $< | grep -q ' [Tt] dream_ch32_rf_ddc_process$$'; then \
	  echo "error: monolithic DDC survived the V3F_DDC build"; exit 1; fi
else
	@$(NM) $< | grep -q 'dream_ch32_rf_ddc_process'
endif
	@$(NM) $< | grep -q 'dream_profile_get_stats'
	@$(NM) $< | grep -q 'gCellMapStorage'
	@$(NM) $< | grep -q 'gPilotCellStorage'
	@$(NM) $< | grep -q 'DMA1_Channel5_IRQHandler'
	@test "$$($(OBJDUMP) -d --disassemble=DMA1_Channel1_IRQHandler $(AUDIO_IO) | grep -c '[[:space:]]mret')" -ge 1
	@test "$$($(OBJDUMP) -d --disassemble=DMA1_Channel5_IRQHandler $(AUDIO_IO) | grep -c '[[:space:]]mret')" -ge 1
	@if $(NM) -u $(AUDIO_IO) $(LIVE_RF_DDC) | grep -Eq '(malloc|calloc|realloc|free|operator new)'; then \
	  echo "error: allocation reached the ADC/I2S real-time driver"; exit 1; fi
	@if test "$$($(OBJDUMP) -dr $(BUILD_DIR)/dream/dream-2.3/src/mlc/Metric.cpp.o | \
	  grep -c 'R_RISCV_CALL_PLT.*_ZNK15CCompactChannelcvfEv')" -gt 17; then \
	  echo "error: compact reliability expansion escaped the once-per-cell metric loops"; exit 1; fi
	@if $(OBJDUMP) -dr $(BUILD_DIR)/dream/dream-2.3/src/mlc/Metric.cpp.o | \
	  grep -q 'R_RISCV_CALL_PLT.*FloatToHalf'; then \
	  echo "error: nested half-float encoder returned to the metric hot path"; exit 1; fi
ifeq ($(AAC_BACKEND),fdk)
	@$(NM) $< | grep -q 'fdk_ch32_allocator_claim_bulk'
	@echo "ELF audit: float-only DRM/raw FDK, Journaline and SRAM phase overlay retained"
else
	@echo "ELF audit: RV32F FFmpeg AAC, Journaline and SRAM phase overlay retained"
endif

allocator-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=c++11 -O2 -Wall -Wextra \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_allocator.cpp \
	  $(PORT_DIR)/tests/dream_ch32_allocator_test.cpp \
	  -o $(BUILD_DIR)/dream-ch32-allocator-test
	$(BUILD_DIR)/dream-ch32-allocator-test
	$(CXX_FOR_BUILD) -std=c++11 -O2 -Wall -Wextra \
	  -I$(FDK_PORT)/include $(FDK_PORT)/src/fdk_ch32_allocator.cpp \
	  $(PORT_DIR)/tests/fdk_ch32_allocator_test.cpp \
	  -o $(BUILD_DIR)/fdk-ch32-allocator-test
	$(BUILD_DIR)/fdk-ch32-allocator-test

runtime-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  $(PORT_DIR)/src/dream_ch32_complex.cpp \
	  $(PORT_DIR)/tests/dream_ch32_complex_test.cpp \
	  -o $(BUILD_DIR)/dream-ch32-runtime-test
	$(BUILD_DIR)/dream-ch32-runtime-test
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra -fno-exceptions \
	  -fno-rtti -DDREAM_REAL_FLOAT=1 -DDREAM_FIXED_FEC=1 \
	  -DDREAM_VITERBI_TEST=1 -DDREAM_CH32H417=1 -DHAVE_STDINT_H=1 \
	  -I$(DREAM_DIR) $(DREAM_DIR)/mlc/ChannelCode.cpp \
	  $(DREAM_DIR)/mlc/ViterbiDecoder.cpp \
	  $(PORT_DIR)/tests/viterbi_packed_decisions_test.cpp \
	  -o $(BUILD_DIR)/viterbi-packed-decisions-test
	$(BUILD_DIR)/viterbi-packed-decisions-test
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_REAL_FLOAT=1 -DDREAM_CH32H417=1 -DHAVE_STDINT_H=1 \
	  -I$(DREAM_DIR) $(DREAM_DIR)/interleaver/BlockInterleaver.cpp \
	  $(DREAM_DIR)/mlc/BitInterleaver.cpp \
	  $(DREAM_DIR)/mlc/ViterbiDecoder.cpp \
	  -ffunction-sections -fdata-sections -Wl,--gc-sections \
	  $(PORT_DIR)/tests/bit_interleaver_inplace_test.cpp \
	  -o $(BUILD_DIR)/bit-interleaver-inplace-test
	$(BUILD_DIR)/bit-interleaver-inplace-test
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_REAL_FLOAT=1 -DDREAM_CH32H417=1 -DHAVE_STDINT_H=1 \
	  -I$(DREAM_DIR) $(PORT_DIR)/tests/matrix_contiguous_test.cpp \
	  -o $(BUILD_DIR)/matrix-contiguous-test
	$(BUILD_DIR)/matrix-contiguous-test
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_REAL_FLOAT=1 -DDREAM_CH32_COMPACT_EQUSIG=1 \
	  -DHAVE_STDINT_H=1 -I$(DREAM_DIR) \
	  $(PORT_DIR)/tests/compact_channel_test.cpp \
	  -o $(BUILD_DIR)/compact-channel-test
	$(BUILD_DIR)/compact-channel-test
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_REAL_FLOAT=1 -DDREAM_EMBEDDED_MINIMAL=1 -DDREAM_CH32H417=1 \
	  -DHAVE_STDINT_H=1 \
	  -I$(DREAM_DIR) $(DREAM_DIR)/util/Settings.cpp \
	  $(PORT_DIR)/src/dream_ch32_stdio.cpp \
	  $(PORT_DIR)/tests/embedded_settings_test.cpp \
	  -o $(BUILD_DIR)/embedded-settings-test
	$(BUILD_DIR)/embedded-settings-test

rf-ddc-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test
	$(BUILD_DIR)/rf-ddc-test
rf-ddc-split-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=1u -DDREAM_CH32_RF_INPUT_STRIDE=8u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=800u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_split_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-split-test
	$(BUILD_DIR)/rf-ddc-split-test

RF_PROBE_FRACTION_BITS ?= 2
.PHONY: rf-ddc-probe
rf-ddc-probe:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -shared -fPIC \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u -DDREAM_CH32_RF_INPUT_STRIDE=8u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=1u -DDREAM_CH32_RF_PREFILTER_8X=1 \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=1u -DDREAM_CH32_RF_POST_GAIN_SHIFT=1u \
	  -DDREAM_CH32_RF_PREFILTER_FRACTION_BITS=$(RF_PROBE_FRACTION_BITS) \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=800u -I$(PORT_DIR)/include \
	  $(PORT_DIR)/tools/rf_ddc_probe.cpp $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  -o $(BUILD_DIR)/rf-ddc-probe.so

rf-ddc-split-test-hp8:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 -DDREAM_CH32_RF_V3_FAST_TABLES=1 \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=1u -DDREAM_CH32_RF_INPUT_STRIDE=8u \
	  -DDREAM_CH32_RF_PREFILTER_8X=1 \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=$(LIVE_RF_CIC_GAIN_SHIFT)u \
	  -DDREAM_CH32_RF_POST_GAIN_SHIFT=$(LIVE_RF_POST_GAIN_SHIFT)u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=800u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_split_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-split-test-hp8
	$(BUILD_DIR)/rf-ddc-split-test-hp8

rf-ddc-test-fast:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-fast
	$(BUILD_DIR)/rf-ddc-test-fast

rf-ddc-test-fast-4m:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=4000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=16u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-fast-4m
	$(BUILD_DIR)/rf-ddc-test-fast-4m

# STM32H743 PA0 is specified for 4.3 Msps at 12 bits.  Exercise the 4 Msps,
# 16:1 CIC specialization used by that board while keeping the CH32 default
# at 5 Msps/20:1.
rf-ddc-test-4m:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=4000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=16u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-4m
	$(BUILD_DIR)/rf-ddc-test-4m

# STM32H743 low-rate profile: longer ADC acquisition time while retaining the
# exact 250 ksps CIC output consumed by the shared rational resampler.
rf-ddc-test-2m:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=8u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=800u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m
	$(BUILD_DIR)/rf-ddc-test-2m

# Current live DMA geometry: one 1,600-sample half-buffer every 800 us.
rf-ddc-test-2m-live:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 -DDREAM_CH32_RF_RESAMPLER_FLASH=1 \
	  -DDREAM_CH32_RF_FULL_SINE_DTCM=1 \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=8u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=40u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m-live
	$(BUILD_DIR)/rf-ddc-test-2m-live

# Filtered 2:1 upper-Nyquist decimator, followed by a 4:1 CIC.
rf-ddc-test-2m-hp2:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 -DDREAM_CH32_RF_RESAMPLER_FLASH=1 \
	  -DDREAM_CH32_RF_FULL_SINE_DTCM=1 \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_INPUT_STRIDE=2u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=4u \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=4u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=40u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m-hp2
	$(BUILD_DIR)/rf-ddc-test-2m-hp2

# RF notch filter followed by 8:1 sampling.
rf-ddc-test-2m-hp8:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_FAST_TABLES=1 -DDREAM_CH32_RF_RESAMPLER_FLASH=1 \
	  -DDREAM_CH32_RF_FULL_SINE_DTCM=1 \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_INPUT_STRIDE=8u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=1u \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=3u \
	  -DDREAM_CH32_RF_POST_GAIN_SHIFT=2u \
	  -DDREAM_CH32_RF_PREFILTER_8X=1 \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=40u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m-hp8
	$(BUILD_DIR)/rf-ddc-test-2m-hp8

# CH32H417 live profile. This explicitly tests the 531 kHz alias onto a
# wanted 781 kHz tone; analog preselection is mandatory.
rf-ddc-test-2m-preselected: LIVE_RF_ADC_SAMPLE_RATE=2000000
rf-ddc-test-2m-preselected: LIVE_RF_DMA_BLOCK_SAMPLES=1600
rf-ddc-test-2m-preselected: LIVE_RF_MAX_OUTPUT_PAIRS=40
rf-ddc-test-2m-preselected: LIVE_RF_INPUT_STRIDE=8
rf-ddc-test-2m-preselected: LIVE_RF_CIC_DECIMATION=1
rf-ddc-test-2m-preselected: LIVE_RF_PREFILTER_8X=0
rf-ddc-test-2m-preselected:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O3 -Wall -Wextra \
	  $(LIVE_RF_DEFS) \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m-preselected
	$(BUILD_DIR)/rf-ddc-test-2m-preselected

rf-ddc-test-2m-fast-preselected: LIVE_RF_ADC_SAMPLE_RATE=2000000
rf-ddc-test-2m-fast-preselected: LIVE_RF_DMA_BLOCK_SAMPLES=1600
rf-ddc-test-2m-fast-preselected: LIVE_RF_MAX_OUTPUT_PAIRS=40
rf-ddc-test-2m-fast-preselected: LIVE_RF_INPUT_STRIDE=8
rf-ddc-test-2m-fast-preselected: LIVE_RF_CIC_DECIMATION=1
rf-ddc-test-2m-fast-preselected: LIVE_RF_PREFILTER_8X=0
rf-ddc-test-2m-fast-preselected:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O3 -Wall -Wextra \
	  $(LIVE_RF_DEFS) -DDREAM_CH32_RF_SHORT_NARROW_FIR=1 \
	  -DDREAM_CH32_RF_TRIM_RESAMPLER=1 -DDREAM_CH32_RF_FAST_TABLES=1 \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2m-fast-preselected
	$(BUILD_DIR)/rf-ddc-test-2m-fast-preselected

# STM32H743 anti-alias-safe low-rate profile.  The 778 kHz image lies above
# the MW broadcast band while the CIC output remains exactly 250 ksps.
rf-ddc-test-2p5m:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  $(LIVE_RF_SHORT_NARROW_FLAGS) $(LIVE_RF_TRIM_RESAMPLER_FLAGS) \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2500000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=10u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1000u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-test-2p5m
	$(BUILD_DIR)/rf-ddc-test-2p5m

# Reproduce Pune's difficult adjacent-channel case without ADC overload: a
# weak wanted component beside a 20 dB-stronger 792 kHz carrier. The STM32
# gain split must preserve the wanted signal without clipping before the
# narrow channel FIR has rejected the blocker.
rf-ddc-headroom-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=4000000u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=16u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=4u \
	  -DDREAM_CH32_RF_POST_GAIN_SHIFT=2u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_headroom_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-headroom-test
	$(BUILD_DIR)/rf-ddc-headroom-test

# Same strong-adjacent test at the actual monolithic V5F RF gain settings.
rf-ddc-headroom-test-2m-hp2:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_INPUT_STRIDE=2u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=4u \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=4u \
	  -DDREAM_CH32_RF_POST_GAIN_SHIFT=2u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=40u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_headroom_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-headroom-test-2m-hp2
	$(BUILD_DIR)/rf-ddc-headroom-test-2m-hp2

rf-ddc-headroom-test-2m-hp8:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_CH32_RF_ADC_SAMPLE_RATE=2000000u \
	  -DDREAM_CH32_RF_INPUT_STRIDE=8u \
	  -DDREAM_CH32_RF_CIC_DECIMATION=1u \
	  -DDREAM_CH32_RF_PREFILTER_8X=1 \
	  -DDREAM_CH32_RF_CIC_GAIN_SHIFT=3u \
	  -DDREAM_CH32_RF_POST_GAIN_SHIFT=2u \
	  -DDREAM_CH32_RF_DMA_BLOCK_SAMPLES=1600u \
	  -DDREAM_CH32_RF_MAX_OUTPUT_PAIRS_PER_BLOCK=40u \
	  -I$(PORT_DIR)/include $(PORT_DIR)/src/dream_ch32_rf_ddc.cpp \
	  $(PORT_DIR)/tests/rf_ddc_headroom_test.cpp -lm \
	  -o $(BUILD_DIR)/rf-ddc-headroom-test-2m-hp8
	$(BUILD_DIR)/rf-ddc-headroom-test-2m-hp8

bandwidth-budget:
	$(PYTHON) $(PORT_DIR)/tools/bandwidth_budget.py

journaline-cache-test:
	@mkdir -p $(BUILD_DIR)
	$(CXX_FOR_BUILD) -std=gnu++11 -O2 -Wall -Wextra \
	  -DDREAM_EMBEDDED_MINIMAL=1 -DDREAM_CH32H417=1 \
	  -DDREAM_JOURNALINE_CACHE_BYTES=12288 \
	  -DDREAM_JOURNALINE_MAX_OBJECTS=3 \
	  -DDREAM_JOURNALINE_STATIC_OBJECTS=3 \
	  -DDREAM_CH32_ALLOCATOR_MAX_SITES=24 \
	  $(DREAM_INCLUDES) $(PORT_DIR)/src/dream_ch32_allocator.cpp \
	  $(DREAM_DIR)/datadecoding/journaline/newsobject.cpp \
	  $(DREAM_DIR)/datadecoding/journaline/newssvcdec_impl.cpp \
	  $(PORT_DIR)/tests/journaline_cache_test.cpp \
	  -o $(BUILD_DIR)/journaline-cache-test
	$(BUILD_DIR)/journaline-cache-test

verify: allocator-test runtime-test rf-ddc-test rf-ddc-test-4m rf-ddc-test-2m \
  rf-ddc-test-2p5m \
  rf-ddc-headroom-test journaline-cache-test xhe-pcm-test \
  memory-lifecycle-run memory-reacquisition-run audit

report: $(BUILD_DIR)/dream-ch32h417-v5f.elf $(BUILD_DIR)/dream-ch32h417-v5f.bin
	$(SIZE) $<
	@wc -c $(BUILD_DIR)/dream-ch32h417-v5f.bin

clean:
	rm -rf $(BUILD_DIR)

-include $(DREAM_OBJECTS:.o=.d) $(FDK_OBJECTS:.o=.d) \
  $(PLATFORM_OBJECTS:.o=.d) $(HARNESS:.o=.d) $(ALLOCATOR:.o=.d) \
  $(AUDIO_IO:.o=.d) $(RF_DDC:.o=.d) $(LIVE_RF_DDC:.o=.d) \
  $(LIVE_USB:.o=.d) \
  $(DREAM_ALLOCATOR:.o=.d) $(COMPLEX_RUNTIME:.o=.d) $(INFLATE:.o=.d) \
  $(STDIO_SHIM:.o=.d)
-include $(NATIVE_DREAM_OBJECTS:.o=.d) $(NATIVE_FDK_OBJECTS:.o=.d)
-include $(NATIVE_DIR)/fdk_ch32_decoder.d \
  $(NATIVE_DIR)/fdk_xhe_pcm_hash_test.d
