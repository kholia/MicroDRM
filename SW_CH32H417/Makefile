# Build the 1 MHz, centered DRM30 receiver with PCM5102 playback.
.DEFAULT_GOAL := all

CH32_CROSS_COMPILE ?= $(or $(shell \
  for compiler in riscv64-elf-gcc riscv-none-elf-gcc riscv64-unknown-elf-gcc; do \
    path=$$(command -v "$$compiler") || continue; \
    test -x "$${path%gcc}g++" || continue; \
    nano=$$("$$path" -print-file-name=nano.specs); \
    nosys=$$("$$path" -print-file-name=nosys.specs); \
    pico=$$("$$path" -print-file-name=picolibc.specs); \
    { test -f "$$nano" && test -f "$$nosys"; } || test -f "$$pico" || continue; \
    printf '%s' "$${path%gcc}"; break; \
  done),riscv-none-elf-)
CH32_FFMPEG_SRC ?= $(abspath ../FFmpeg)
CH32_V3F_BOOT_CROSS_COMPILE ?= $(CH32_CROSS_COMPILE)
CH32_BUILD_DIR ?= $(CURDIR)/build/dac
CH32_FFMPEG_JOBS ?= 4
CH32_WLINK ?= wlink
CH32_WLINK_FLAGS ?= --speed low

RF_INPUT_MODE ?= centered
RF_TUNE_HZ ?= 1000000
V3F_DDC ?= 0
PCM_OUTPUT ?= 1
CENTERED_ADC_RATE ?= $(if $(filter 0-1,$(V3F_DDC)-$(PCM_OUTPUT)),444444,2500000)
USB_AUDIO ?= 0
PCM_I2S ?= 3
XHE_PCM_RATE ?= 48000
CHANNEL_OPTIMIZATIONS ?= 1
PILOT_GRID_ROTATION ?= 1
SLIDING_MODE_SCORE ?= 1
MSC_ITERATIONS ?= 1
V5F_CODEC_ITCM ?= $(if $(filter centered-0-1-444444,$(RF_INPUT_MODE)-$(V3F_DDC)-$(PCM_OUTPUT)-$(CENTERED_ADC_RATE)),1,0)
# GCC 14 with Picolibc needs the extra ITCM space occupied by the
# USAC frame entry point. Other decoder hot paths still use ITCM.
CH32_NANO_SPECS := $(shell $(CH32_CROSS_COMPILE)gcc -print-file-name=nano.specs 2>/dev/null)
FFMPEG_CH32_EXTRA_CFLAGS ?= $(if $(and $(filter 1,$(V5F_CODEC_ITCM)),$(wildcard $(CH32_NANO_SPECS))),-DFFMPEG_MCU_ITCM_USAC=1,)

PORT_MAKE_ARGS = AAC_BACKEND=ffmpeg CROSS_COMPILE="$(CH32_CROSS_COMPILE)" \
  V3F_BOOT_CROSS_COMPILE="$(CH32_V3F_BOOT_CROSS_COMPILE)" \
  FFMPEG_SRC="$(abspath $(CH32_FFMPEG_SRC))" BUILD_DIR="$(abspath $(CH32_BUILD_DIR))" \
  FFMPEG_JOBS="$(CH32_FFMPEG_JOBS)" \
  RF_INPUT_MODE=$(RF_INPUT_MODE) RF_TUNE_HZ=$(RF_TUNE_HZ) V3F_DDC=$(V3F_DDC) \
  CENTERED_ADC_RATE=$(CENTERED_ADC_RATE) PCM_OUTPUT=$(PCM_OUTPUT) USB_AUDIO=$(USB_AUDIO) \
  PCM_I2S=$(PCM_I2S) XHE_PCM_RATE=$(XHE_PCM_RATE) \
  CHANNEL_OPTIMIZATIONS=$(CHANNEL_OPTIMIZATIONS) PILOT_GRID_ROTATION=$(PILOT_GRID_ROTATION) \
  SLIDING_MODE_SCORE=$(SLIDING_MODE_SCORE) MSC_ITERATIONS=$(MSC_ITERATIONS) \
  V5F_CODEC_ITCM=$(V5F_CODEC_ITCM) FFMPEG_CH32_EXTRA_CFLAGS="$(FFMPEG_CH32_EXTRA_CFLAGS)"

DIAGNOSTIC_SPLIT_ARGS = RF_INPUT_MODE=usb V3F_DDC=1 V5F_CODEC_ITCM=0 \
  PCM_OUTPUT=0 USB_AUDIO=1 FFMPEG_CH32_EXTRA_CFLAGS=

.PHONY: all build-ch32h417 flash-ch32h417 check-ffmpeg \
  build-ch32h417-spectrum build-ch32h417-iq-capture build-ch32h417-usb-audio-test
all: build-ch32h417

build-ch32h417: check-ffmpeg
	$(MAKE) -C mcu-pilot/ch32h417 $(PORT_MAKE_ARGS) live-image

build-ch32h417-spectrum:
	$(MAKE) -C mcu-pilot/ch32h417 $(PORT_MAKE_ARGS) V5F_CODEC_ITCM=0 spectrum-image

build-ch32h417-iq-capture: check-ffmpeg
	$(MAKE) -C mcu-pilot/ch32h417 $(PORT_MAKE_ARGS) $(DIAGNOSTIC_SPLIT_ARGS) iq-capture-image

build-ch32h417-usb-audio-test: check-ffmpeg
	$(MAKE) -C mcu-pilot/ch32h417 $(PORT_MAKE_ARGS) $(DIAGNOSTIC_SPLIT_ARGS) usb-audio-test-image

check-ffmpeg:
	@test -f "$(CH32_FFMPEG_SRC)/configure" || { \
	  printf '%s\n' "FFmpeg source missing at $(CH32_FFMPEG_SRC)." \
	    "From the MicroDRM root, run git submodule update --init -- FFmpeg." \
    "Set CH32_FFMPEG_SRC to use a separate compatible checkout." >&2; \
	  exit 1; \
	}

# Program the combined V3F bootstrap and V5F receiver.
flash-ch32h417: build-ch32h417
	$(CH32_WLINK) $(CH32_WLINK_FLAGS) --chip CH32H41X flash --erase -a 0x08000000 \
	  "$(abspath $(CH32_BUILD_DIR))/dream-ch32h417-live.bin"
