.DEFAULT_GOAL := all

FIRMWARE_TARGETS := build-ch32h417 flash-ch32h417 build-ch32h417-spectrum \
  build-ch32h417-iq-capture build-ch32h417-usb-audio-test
RP2350_TARGETS := build-rp2350-pizero build-rp2350-pizero-fdk build-rp2350-pizero-no-codec build-rp2350-pizero-psram \
  build-rp2350-fruit-jam build-rp2350-fruit-jam-sbr build-rp2350-fruit-jam-sbr-split build-rp2350-fruit-jam-sbr-lite build-rp2350-fruit-jam-fdk \
  build-rp2350-fruit-jam-sbr-lite-usb24 \
  build-rp2350-fruit-jam-no-codec build-rp2350-fruit-jam-psram \
  build-rp2350-core2350b-sbr-lite-usb24 build-rp2350-core2350b-psram
RP2350_TOOLCHAIN ?= 1.95.0
RP2350_RUST_TARGET := thumbv8m.main-none-eabihf
RP2350_USB_CLOCK ?= 288
FRUIT_JAM_CORE_MV ?= 1200
FRUIT_JAM_QMI_PROFILE ?= standard
PIZERO_PSRAM_CLOCK ?= 150
FRUIT_JAM_PSRAM_CLOCK ?= 150
CORE2350B_PSRAM_CLOCK ?= 150
PYTHON ?= python3
CAT_PORT ?= /dev/ttyACM0
DEBUG_PORT ?=
KHZ ?= 1000
RP2350_UF2 ?= SW_RP2350/build/core2350b-mw-sbr-split-lite-usb24-384-1300mv-qmi-trial.uf2
RP2350_MOUNT ?=
RECORD_SECONDS ?= 30
RECORD_WAV ?= fruit-jam.wav

DOCKER ?= docker
DOCKER_BUILD_JOBS ?= 4
DOCKER_OUTPUT_DIR ?= SW_CH32H417/build/docker
DOCKER_FIRMWARE := $(DOCKER_OUTPUT_DIR)/dream-ch32h417-live.bin
CH32_WLINK ?= wlink
CH32_WLINK_FLAGS ?= --speed low

.PHONY: all build docker flash flash-ch32h417-docker $(FIRMWARE_TARGETS) $(RP2350_TARGETS) setup-rp2350 listen stop-listening record debug drm-tune
all build: build-rp2350-core2350b-sbr-lite-usb24

$(FIRMWARE_TARGETS):
	$(MAKE) -C SW_CH32H417 $@

# Requires Python 3.12+, Rust, Arm GNU, CMake, GNU Make and patch.
# Run once per checkout/toolchain. UF2s are written to SW_RP2350/build/.
setup-rp2350:
	git submodule update --init -- SW_RP2350/decdrm-upstream FFmpeg
	rustup target add $(RP2350_RUST_TARGET) --toolchain $(RP2350_TOOLCHAIN)

build-rp2350-pizero:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board pizero --clock $(RP2350_USB_CLOCK)

build-rp2350-pizero-fdk:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board pizero --clock $(RP2350_USB_CLOCK) --codec fdk

build-rp2350-pizero-no-codec:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board pizero --clock $(RP2350_USB_CLOCK) --codec none

# Set PIZERO_PSRAM_CLOCK=288 to test the receiver's overclocked timing.
build-rp2350-pizero-psram:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board pizero \
	    --psram-test --psram-clock $(PIZERO_PSRAM_CLOCK)

build-rp2350-fruit-jam:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK)

build-rp2350-fruit-jam-sbr:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK) --codec sbr

build-rp2350-fruit-jam-sbr-split:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK) --codec sbr --split-sbr

build-rp2350-fruit-jam-sbr-lite:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK) \
	    --core-mv $(FRUIT_JAM_CORE_MV) --codec sbr --split-sbr --sbr-lite

build-rp2350-fruit-jam-sbr-lite-usb24: RP2350_BOARD = fruit-jam
build-rp2350-fruit-jam-sbr-lite-usb24: RP2350_CORE_MV = $(FRUIT_JAM_CORE_MV)
build-rp2350-fruit-jam-sbr-lite-usb24: RP2350_QMI_PROFILE = $(FRUIT_JAM_QMI_PROFILE)

build-rp2350-fruit-jam-fdk:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK) --codec fdk

build-rp2350-fruit-jam-no-codec:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam --clock $(RP2350_USB_CLOCK) --codec none

build-rp2350-fruit-jam-psram:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board fruit-jam \
	    --psram-test --psram-clock $(FRUIT_JAM_PSRAM_CLOCK) --core-mv $(FRUIT_JAM_CORE_MV) \
	    --qmi-profile $(FRUIT_JAM_QMI_PROFILE)

build-rp2350-core2350b-sbr-lite-usb24: RP2350_USB_CLOCK = 384
build-rp2350-core2350b-sbr-lite-usb24: CORE2350B_CORE_MV ?= $(if $(filter 384,$(RP2350_USB_CLOCK)),1300,1200)
build-rp2350-core2350b-sbr-lite-usb24: CORE2350B_QMI_PROFILE ?= $(if $(filter 384,$(RP2350_USB_CLOCK)),trial,standard)
build-rp2350-core2350b-sbr-lite-usb24: RP2350_BOARD = core2350b
build-rp2350-core2350b-sbr-lite-usb24: RP2350_CORE_MV = $(CORE2350B_CORE_MV)
build-rp2350-core2350b-sbr-lite-usb24: RP2350_QMI_PROFILE = $(CORE2350B_QMI_PROFILE)
build-rp2350-fruit-jam-sbr-lite-usb24 build-rp2350-core2350b-sbr-lite-usb24:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board $(RP2350_BOARD) --clock $(RP2350_USB_CLOCK) \
	    --core-mv $(RP2350_CORE_MV) --qmi-profile $(RP2350_QMI_PROFILE) \
	    --codec sbr --split-sbr --sbr-lite --usb-audio-24k

build-rp2350-core2350b-psram: CORE2350B_CORE_MV ?= 1200
build-rp2350-core2350b-psram: CORE2350B_QMI_PROFILE ?= standard
build-rp2350-core2350b-psram:
	$(PYTHON) SW_RP2350/build.py --toolchain $(RP2350_TOOLCHAIN) --board core2350b \
	    --psram-test --psram-clock $(CORE2350B_PSRAM_CLOCK) --core-mv $(CORE2350B_CORE_MV) \
	    --qmi-profile $(CORE2350B_QMI_PROFILE)

listen:
	@$(PYTHON) SW_RP2350/listen.py start $(if $(LISTEN_BOARD),--board $(LISTEN_BOARD))

stop-listening:
	@$(PYTHON) SW_RP2350/listen.py stop $(if $(LISTEN_BOARD),--board $(LISTEN_BOARD))

record: export MICRODRM_RECORD_SECONDS = $(RECORD_SECONDS)
record: export MICRODRM_RECORD_WAV = $(RECORD_WAV)
record:
	@$(PYTHON) SW_RP2350/listen.py record --seconds="$$MICRODRM_RECORD_SECONDS" --output="$$MICRODRM_RECORD_WAV"

debug:
	@$(PYTHON) SW_RP2350/debug_usb.py $(if $(DEBUG_PORT),--port "$(DEBUG_PORT)")

drm-tune:
	@$(PYTHON) SW_RP2350/cat_drm.py --port "$(CAT_PORT)" --khz "$(KHZ)" --mode b
	@$(MAKE) --no-print-directory debug

docker:
	$(MAKE) -C SW_CH32H417 check-ffmpeg CH32_FFMPEG_SRC="$(CURDIR)/FFmpeg"
	$(DOCKER) buildx build $(DOCKER_BUILD_ARGS) --platform linux/amd64 --target firmware \
	    --build-arg BUILD_JOBS="$(DOCKER_BUILD_JOBS)" \
	    --output "type=local,dest=$(DOCKER_OUTPUT_DIR)" .

flash:
	@set -e; \
	    image="$(RP2350_UF2)"; \
	    mount="$(RP2350_MOUNT)"; \
	    if [ -z "$$mount" ]; then mount="/run/media/$$(id -un)/RP2350"; fi; \
	    if [ ! -f "$$image" ] || [ ! -s "$$image" ]; then \
	        printf 'UF2 missing or empty at %s. Run make first.\n' "$$image" >&2; \
	        exit 1; \
	    fi; \
	    if ! mountpoint -q -- "$$mount"; then \
	        stty -F "$(CAT_PORT)" 1200; \
	        printf 'Waiting for the RP2350 drive at %s\n' "$$mount"; \
	        attempts=15; \
	        while [ "$$attempts" -gt 0 ] && ! mountpoint -q -- "$$mount"; do \
	            sleep 1; \
	            attempts=$$((attempts - 1)); \
	        done; \
	    fi; \
	    if ! mountpoint -q -- "$$mount" || [ ! -f "$$mount/INFO_UF2.TXT" ]; then \
	        printf 'RP2350 BOOTSEL drive unavailable at %s. Set RP2350_MOUNT to its mount path.\n' "$$mount" >&2; \
	        exit 1; \
	    fi; \
	    cp -- "$$image" "$$mount/"; \
	    sync

flash-ch32h417-docker:
	@test -f "$(DOCKER_FIRMWARE)" && test -s "$(DOCKER_FIRMWARE)" || { \
	    printf '%s\n' "Firmware missing or empty at $(DOCKER_FIRMWARE). Run make docker first." >&2; \
	    exit 1; \
	}
	$(CH32_WLINK) $(CH32_WLINK_FLAGS) --chip CH32H41X flash --erase -a 0x08000000 \
	    "$(DOCKER_FIRMWARE)"

loopback:
	python3 SW_RP2350/cat_drm.py --port /dev/ttyACM0 --khz 1000 --wait-lock 15
