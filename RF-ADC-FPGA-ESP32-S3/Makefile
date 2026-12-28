.DEFAULT_GOAL := build-v1

ESP_IDF_IMAGE ?= espressif/idf:release-v6.1
ESP_DOCKER_CONTEXT ?= default
ESP_IDF_PLATFORM ?= linux/$(if $(filter arm64 aarch64,$(shell uname -m)),arm64,amd64)
ESP_PORT ?=
ESP_BAUD ?= 460800
ESP_EARLY_PORT_GLOB ?= /dev/cu.usbmodem*
ESP_EARLY_TIMEOUT ?= 45
LIVE_S3_DEFAULTS ?= sdkconfig.defaults
LIVE_S3_BUILD_DIR ?= build/esp32s3-live-pcm5102-8m
SPLIT_S3_BUILD_DIR ?= build/esp32s3-split-ofdm-static-8m
SPLIT_STAGE ?= equalized
SPLIT_XHE_CODEC ?= fdk
SPLIT_S3_FPGA_BUILD_DIR ?= build/esp32s3-split-ofdm-agm-boot
SPLIT_S3_CYCLONE4_BUILD_DIR ?= build/esp32s3-split-ofdm-cyclone4-jtag-arm64
AGM_FPGA_NCONFIG_GPIO ?= 38
AGM_FPGA_NSTATUS_GPIO ?= 39
AGM_FPGA_CONF_DONE_GPIO ?= 40
AGM_FPGA_DCLK_GPIO ?= 41
AGM_FPGA_DATA0_GPIO ?= 42
AGM_FPGA_SPI_CS_GPIO ?= 9
AGM_FPGA_CLOCK_HZ ?= 2000000
CYCLONE4_DFT1_CLK_GPIO ?= 13
CYCLONE4_DFT1_DATA_GPIO ?= 14
CYCLONE4_DFT1_CS_GPIO ?= 11
CYCLONE4_RESET_GPIO ?= 10
CYCLONE4_LOCK_GPIO ?= 9
SPLIT_REPLAY_CAPTURE_SECONDS ?= 20
SPLIT_IQ_FIXTURE ?= mcu-pilot/assets/spyserver_778k_24k.cs8
LIVE_S3_SIGNAL_RATE ?= 24000
LIVE_S3_IQ_RING_MS ?= 1500
LIVE_S3_PCM_RING_MS ?= 1500
SPYSERVER_HOST ?= 192.168.1.53
SPYSERVER_PORT ?= 5555
LIVE_SPYSERVER_FREQUENCY ?= 778000
AGM_SUPRA_IMAGE ?= dhiru/supra:latest
FPGA_USB_BLASTER_CABLE ?= usb-blaster
FPGA_QUARTUS_CABLE ?= USB-Blaster [USB-0]
FPGA_PINMAP_APPROVED ?= NO
USB_IQ_FREQUENCY ?= 792000
USB_IQ_CDC_PORT ?=
SDRPP_RIGCTL_HOST ?= 127.0.0.1
SDRPP_RIGCTL_PORT ?= 4532
SDRPP_SOURCE_DIR ?= $(HOME)/repos/SDRPlusPlus
SDRPP_BUILD_DIR ?= $(SDRPP_SOURCE_DIR)/build
SDRPP_BIN ?= $(SDRPP_BUILD_DIR)/sdrpp
SDRPP_ROOT ?= $(HOME)/.config/sdrpp
USB_IQ_SDRPP_SOURCE_DIR := mcu-pilot/usb-iq-sdr/sdrpp-source
USB_IQ_SDRPP_MODULE_EXT := $(if $(filter Darwin,$(shell uname -s)),dylib,so)
USB_IQ_SDRPP_MODULE := $(USB_IQ_SDRPP_SOURCE_DIR)/build/dream_baby_sdr_source.$(USB_IQ_SDRPP_MODULE_EXT)

.PHONY: build-qualification-runner build-live-pcm5102-s3 verify-live-pcm5102-s3 flash-live-pcm5102-s3 \
	build-split-ofdm-host fetch-fdk-aac build-split-ofdm-s3 verify-split-ofdm-s3 \
	flash-split-ofdm-s3 build-split-ofdm-s3-agm-boot verify-split-ofdm-s3-agm-boot flash-split-ofdm-s3-agm-boot \
	build-split-ofdm-s3-cyclone4-jtag verify-split-ofdm-s3-cyclone4-jtag flash-split-ofdm-s3-cyclone4-jtag run-split-ofdm-live \
	replay-split-ofdm-hw qualify-split-ofdm build-fpga-frontend build-fpga-frontend-ag10k \
	build-fpga-frontend-ag16k build-fpga-ddc-production-ag10k build-fpga-ddc-production-ag16k build-fpga-mode-a-fft-production-ag16k \
	build-fpga-fft-ag10k build-fpga-fft-ag16k build-fpga-fft-pingpong-ag10k build-fpga-equalized-link-ag16k \
	build-fpga-channel-linear-ag10k build-fpga-channel-linear-ag16k build-fpga-channel-wiener-ag10k build-fpga-channel-wiener-ag16k \
	build-fpga-equalizer-ag10k build-fpga-equalizer-ag16k verilator-fpga-smoke verilator-fpga-iq-replay \
	verilator-fpga-spectrum verilator-fpga-golden verilator-fpga-fft verilator-fpga-fft-golden \
	verilator-fpga-fft-replay verilator-fpga-fft-pingpong verilator-fpga-channel-golden verilator-fpga-wiener-golden \
	verilator-fpga-channel-linear verilator-fpga-channel-wiener verilator-fpga-equalizer-q8 verilator-fpga-equalizer-pcm \
	verilator-fpga-equalized-pipeline verilator-fpga-equalized-link verilator-fpga-equalized-link-pcm verilator-fpga-equalized-spi \
	verilator-fpga-mode-a-cp verilator-fpga-mode-a-fft verilator-fpga-mode-a-fft-spi verilator-fpga-mode-a-fft-pcm \
	verilator-ms9280-ddc build-fpga-ad9226-ep4ce6 build-fpga-ad9226-ep4ce6-27 build-fpga-ad9226-ep4ce6-50 \
	verify-fpga-ad9226-ep4ce6 report-fpga-ad9226-ep4ce6 detect-fpga-usb-blaster build-fpga-ad9226-ep4ce6-50-jic \
	build-fpga-ad9226-ep4ce6-50-rbf program-fpga-ad9226-ep4ce6-50-sram program-fpga-ad9226-ep4ce6-50-flash verify-usb-iq-sdr-fpga \
	build-usb-iq-sdr-fpga report-usb-iq-sdr-fpga build-usb-iq-sdr-fpga-rbf program-usb-iq-sdr-fpga-sram \
	program-usb-iq-sdr-fpga-flash verify-usb-iq-sdr-fpga-panorama build-usb-iq-sdr-fpga-panorama report-usb-iq-sdr-fpga-panorama \
	build-usb-iq-sdr-fpga-panorama-rbf program-usb-iq-sdr-fpga-panorama-sram program-usb-iq-sdr-fpga-panorama-flash build-usb-iq-sdr-s3 \
	flash-usb-iq-sdr-s3 tune-usb-iq-sdr run-usb-iq-sdr-tune-bridge build-usb-iq-sdr-sdrpp-source \
	verify-usb-iq-sdr-sdrpp-source install-usb-iq-sdr-sdrpp-source install-usb-iq-sdr-sdrpp-source-linux uninstall-usb-iq-sdr-sdrpp-source \
	run-usb-iq-sdr-sdrpp build-usb-iq-sdr-s3-tone flash-usb-iq-sdr-s3-tone verify-usb-iq-sdr-fpga-tone \
	build-usb-iq-sdr-fpga-tone build-usb-iq-sdr-fpga-tone-rbf program-usb-iq-sdr-fpga-tone-sram build-usb-iq-sdr-s3-fpga-tone \
	flash-usb-iq-sdr-s3-fpga-tone build-usb-iq-sdr-isolation-gates capture-usb-iq-sdr-s3-early verilator-fpga-e2e-capture \
	monitor check-port

build-qualification-runner:
	DREAM_QUALIFICATION_RUNNER=1 \
		./mcu-pilot/tools/build_portable_host.sh

build-live-pcm5102-s3:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_BUILD_DIR)" \
	ESP_IDF_SDKCONFIG_DEFAULTS="$(LIVE_S3_DEFAULTS)" DREAM_LIVE_SPI_IQ=0 \
	DREAM_LIVE_SIGNAL_RATE="$(LIVE_S3_SIGNAL_RATE)" \
	DREAM_LIVE_IQ_RING_MS="$(LIVE_S3_IQ_RING_MS)" \
	DREAM_LIVE_PCM_RING_MS="$(LIVE_S3_PCM_RING_MS)" \
	DREAM_LIVE_SPYSERVER_FREQUENCY="$(LIVE_SPYSERVER_FREQUENCY)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/build_docker.sh
	@$(MAKE) --no-print-directory verify-live-pcm5102-s3

verify-live-pcm5102-s3:
	DREAM_LIVE_SPI_IQ=0 DREAM_LIVE_SIGNAL_RATE="$(LIVE_S3_SIGNAL_RATE)" \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_BUILD_DIR)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/verify_build.sh

flash-live-pcm5102-s3: check-port verify-live-pcm5102-s3
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_BUILD_DIR)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/flash.sh

build-split-ofdm-host:
	./mcu-pilot/tools/build_spyserver_bridge.sh
	./mcu-pilot/split-ofdm-s3/tools/build_host.sh

fetch-fdk-aac:
	./mcu-pilot/tools/fetch_fdk_aac.sh

build-split-ofdm-s3:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_BUILD_DIR)" \
	DREAM_XHE_CODEC="$(SPLIT_XHE_CODEC)" \
		./mcu-pilot/split-ofdm-s3/tools/build_firmware_docker.sh
	@$(MAKE) --no-print-directory verify-split-ofdm-s3

verify-split-ofdm-s3:
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/verify_build.sh

flash-split-ofdm-s3: check-port verify-split-ofdm-s3
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/flash.sh

build-split-ofdm-s3-agm-boot: check-agm-fpga-gpios build-fpga-mode-a-fft-production-ag16k
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_FPGA_BUILD_DIR)" \
	DREAM_XHE_CODEC="$(SPLIT_XHE_CODEC)" \
	DREAM_AGM_FPGA_BOOT=1 \
	DREAM_FPGA_OFDM_SOURCE=1 \
	DREAM_AGM_FPGA_RBF=/project/mcu-pilot/fpga-ms9280-front-end/build/mode-a-fft-production-ag16k/ms9280_mode_a_fft_ag16k_slave.rbf \
	DREAM_AGM_FPGA_NCONFIG_GPIO="$(AGM_FPGA_NCONFIG_GPIO)" \
	DREAM_AGM_FPGA_NSTATUS_GPIO="$(AGM_FPGA_NSTATUS_GPIO)" \
	DREAM_AGM_FPGA_CONF_DONE_GPIO="$(AGM_FPGA_CONF_DONE_GPIO)" \
	DREAM_AGM_FPGA_DCLK_GPIO="$(AGM_FPGA_DCLK_GPIO)" \
	DREAM_AGM_FPGA_DATA0_GPIO="$(AGM_FPGA_DATA0_GPIO)" \
	DREAM_AGM_FPGA_SPI_CS_GPIO="$(AGM_FPGA_SPI_CS_GPIO)" \
	DREAM_AGM_FPGA_CLOCK_HZ="$(AGM_FPGA_CLOCK_HZ)" \
		./mcu-pilot/split-ofdm-s3/tools/build_firmware_docker.sh
	@$(MAKE) --no-print-directory verify-split-ofdm-s3-agm-boot

verify-split-ofdm-s3-agm-boot:
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_FPGA_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/verify_build.sh

flash-split-ofdm-s3-agm-boot: check-port verify-split-ofdm-s3-agm-boot
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_FPGA_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/flash.sh

build-split-ofdm-s3-cyclone4-jtag:
	DOCKER_CONTEXT="$(ESP_DOCKER_CONTEXT)" \
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_CYCLONE4_BUILD_DIR)" \
	DREAM_XHE_CODEC="$(SPLIT_XHE_CODEC)" \
	DREAM_AGM_FPGA_BOOT=0 \
	DREAM_EXTERNAL_FPGA_CONFIGURED=1 \
	DREAM_FPGA_OFDM_SOURCE=1 \
	DREAM_AGM_FPGA_DCLK_GPIO="$(CYCLONE4_DFT1_CLK_GPIO)" \
	DREAM_AGM_FPGA_DATA0_GPIO="$(CYCLONE4_DFT1_DATA_GPIO)" \
	DREAM_AGM_FPGA_SPI_CS_GPIO="$(CYCLONE4_DFT1_CS_GPIO)" \
	DREAM_EXTERNAL_FPGA_RESET_GPIO="$(CYCLONE4_RESET_GPIO)" \
	DREAM_EXTERNAL_FPGA_LOCK_GPIO="$(CYCLONE4_LOCK_GPIO)" \
		./mcu-pilot/split-ofdm-s3/tools/build_firmware_docker.sh
	@$(MAKE) --no-print-directory verify-split-ofdm-s3-cyclone4-jtag

verify-split-ofdm-s3-cyclone4-jtag:
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_CYCLONE4_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/verify_build.sh
	@cache="mcu-pilot/split-ofdm-s3/$(SPLIT_S3_CYCLONE4_BUILD_DIR)/CMakeCache.txt"; \
		grep -Eq '^DREAM_AGM_FPGA_DCLK_GPIO:STRING=$(CYCLONE4_DFT1_CLK_GPIO)$$' "$$cache" && \
		grep -Eq '^DREAM_AGM_FPGA_DATA0_GPIO:STRING=$(CYCLONE4_DFT1_DATA_GPIO)$$' "$$cache" && \
		grep -Eq '^DREAM_AGM_FPGA_SPI_CS_GPIO:STRING=$(CYCLONE4_DFT1_CS_GPIO)$$' "$$cache" && \
		grep -Eq '^DREAM_EXTERNAL_FPGA_RESET_GPIO:STRING=$(CYCLONE4_RESET_GPIO)$$' "$$cache" && \
		grep -Eq '^DREAM_EXTERNAL_FPGA_LOCK_GPIO:STRING=$(CYCLONE4_LOCK_GPIO)$$' "$$cache" || \
		{ echo "Cyclone-IV/S3 GPIO profile check failed: $$cache" >&2; exit 1; }
	@echo "PASS: Cyclone-IV DFT1 GPIO contract CLK=13 DATA=14 CS=11 RESET_N=10 LOCK=9"

flash-split-ofdm-s3-cyclone4-jtag: check-port verify-split-ofdm-s3-cyclone4-jtag
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(SPLIT_S3_CYCLONE4_BUILD_DIR)" \
		./mcu-pilot/split-ofdm-s3/tools/flash.sh

run-split-ofdm-live:
	@test -n "$(SPLIT_S3_IP)" || \
		{ echo "Set SPLIT_S3_IP to the address printed by the S3" >&2; exit 2; }
	DREAM_SPLIT_TARGET="$(SPLIT_S3_IP):7373" \
	DREAM_SPLIT_STAGE="$(SPLIT_STAGE)" \
	SPYSERVER_HOST="$(SPYSERVER_HOST)" SPYSERVER_PORT="$(SPYSERVER_PORT)" \
	SPYSERVER_FREQUENCY="$(LIVE_SPYSERVER_FREQUENCY)" \
		./mcu-pilot/split-ofdm-s3/tools/run_live_host.sh

replay-split-ofdm-hw:
	@test -n "$(SPLIT_S3_IP)" || \
		{ echo "Set SPLIT_S3_IP to the address printed by the S3" >&2; exit 2; }
	DREAM_SPLIT_TARGET="$(SPLIT_S3_IP):7373" \
	DREAM_SPLIT_STAGE="$(SPLIT_STAGE)" \
	SPLIT_IQ_FIXTURE="$(SPLIT_IQ_FIXTURE)" \
	SPLIT_REPLAY_CAPTURE_SECONDS="$(SPLIT_REPLAY_CAPTURE_SECONDS)" \
		./mcu-pilot/split-ofdm-s3/tools/replay_prerecorded_to_s3.sh

qualify-split-ofdm:
	./mcu-pilot/split-ofdm-s3/tools/qualify_prerecorded.sh

build-fpga-frontend:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" all

build-fpga-frontend-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" ag10k

build-fpga-frontend-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" ag16k

build-fpga-ddc-production-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" ddc-production-ag10k

build-fpga-ddc-production-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" ddc-production-ag16k

build-fpga-mode-a-fft-production-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" mode-a-fft-production-ag16k

build-fpga-fft-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" fft576-ag10k

build-fpga-fft-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" fft576-ag16k

build-fpga-fft-pingpong-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" fft576-pingpong-ag10k

build-fpga-equalized-link-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" equalized-link-ag16k

build-fpga-channel-linear-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" channel-linear-ag10k

build-fpga-channel-linear-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" channel-linear-ag16k

build-fpga-channel-wiener-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" channel-wiener-ag10k

build-fpga-channel-wiener-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" channel-wiener-ag16k

build-fpga-equalizer-ag10k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" equalizer-ag10k

build-fpga-equalizer-ag16k:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end IMAGE="$(AGM_SUPRA_IMAGE)" equalizer-ag16k

verilator-fpga-smoke:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-smoke

verilator-fpga-iq-replay:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-iq-replay

verilator-fpga-spectrum:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-spectrum

verilator-fpga-golden:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-golden

verilator-fpga-fft:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-fft576

verilator-fpga-fft-golden:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-fft576-golden

verilator-fpga-fft-replay:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-fft576-replay

verilator-fpga-fft-pingpong:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-fft576-pingpong

verilator-fpga-channel-golden:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-channel-golden

verilator-fpga-wiener-golden:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-wiener-golden

verilator-fpga-channel-linear:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-channel-linear

verilator-fpga-channel-wiener:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-channel-wiener

verilator-fpga-equalizer-q8:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalizer-q8

verilator-fpga-equalizer-pcm:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalizer-pcm

verilator-fpga-equalized-pipeline:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalized-pipeline

verilator-fpga-equalized-link:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalized-link

verilator-fpga-equalized-link-pcm:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalized-link-pcm

verilator-fpga-equalized-spi:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-equalized-spi

verilator-fpga-mode-a-cp:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-mode-a-cp

verilator-fpga-mode-a-fft:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-mode-a-fft

verilator-fpga-mode-a-fft-spi:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-mode-a-fft-spi

verilator-fpga-mode-a-fft-pcm:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-mode-a-fft-pcm

verilator-ms9280-ddc:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-ms9280-ddc

build-fpga-ad9226-ep4ce6:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 fit

build-fpga-ad9226-ep4ce6-27:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 fit-27

build-fpga-ad9226-ep4ce6-50:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 fit-50

verify-fpga-ad9226-ep4ce6:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 verify

report-fpga-ad9226-ep4ce6:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 report

detect-fpga-usb-blaster:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 detect-usb-blaster \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

build-fpga-ad9226-ep4ce6-50-jic:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 jic-50

build-fpga-ad9226-ep4ce6-50-rbf:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 rbf-50

program-fpga-ad9226-ep4ce6-50-sram:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 program-50-sram \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

program-fpga-ad9226-ep4ce6-50-flash:
	$(MAKE) -C mcu-pilot/fpga-ad9226-cyclone4 program-50-flash \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		QUARTUS_CABLE="$(FPGA_QUARTUS_CABLE)"

verify-usb-iq-sdr-fpga:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga verify
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror \
		-Imcu-pilot/usb-iq-sdr/esp32s3/main \
		mcu-pilot/usb-iq-sdr/esp32s3/main/tune_protocol.c \
		mcu-pilot/usb-iq-sdr/esp32s3/tools/test_tune_protocol.c \
		-o /tmp/dream_usb_iq_tune_protocol
	/tmp/dream_usb_iq_tune_protocol

build-usb-iq-sdr-fpga:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga fit

report-usb-iq-sdr-fpga:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga report

build-usb-iq-sdr-fpga-rbf:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga rbf

program-usb-iq-sdr-fpga-sram:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga program-sram \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

program-usb-iq-sdr-fpga-flash:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga program-flash \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

verify-usb-iq-sdr-fpga-panorama:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga verify-panorama-filter

build-usb-iq-sdr-fpga-panorama:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga fit-panorama

report-usb-iq-sdr-fpga-panorama:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga report-panorama

build-usb-iq-sdr-fpga-panorama-rbf: build-usb-iq-sdr-fpga-panorama
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga rbf-panorama

program-usb-iq-sdr-fpga-panorama-sram:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga program-panorama-sram \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

program-usb-iq-sdr-fpga-panorama-flash:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga program-panorama-flash \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

build-usb-iq-sdr-s3:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_DOCKER_CONTEXT="$(ESP_DOCKER_CONTEXT)" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/build_docker.sh

flash-usb-iq-sdr-s3: check-port
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/flash.sh

tune-usb-iq-sdr:
	python3 mcu-pilot/usb-iq-sdr/tools/sdrpp_tune_bridge.py \
		$(if $(USB_IQ_CDC_PORT),--serial "$(USB_IQ_CDC_PORT)",) \
		--frequency "$(USB_IQ_FREQUENCY)"

run-usb-iq-sdr-tune-bridge:
	python3 mcu-pilot/usb-iq-sdr/tools/sdrpp_tune_bridge.py \
		$(if $(USB_IQ_CDC_PORT),--serial "$(USB_IQ_CDC_PORT)",) \
		--rigctl-host "$(SDRPP_RIGCTL_HOST)" \
		--rigctl-port "$(SDRPP_RIGCTL_PORT)"

build-usb-iq-sdr-sdrpp-source:
	cmake -S "$(USB_IQ_SDRPP_SOURCE_DIR)" \
		-B "$(USB_IQ_SDRPP_SOURCE_DIR)/build" \
		-DSDRPP_SOURCE_DIR="$(SDRPP_SOURCE_DIR)" \
		-DSDRPP_BUILD_DIR="$(SDRPP_BUILD_DIR)"
	cmake --build "$(USB_IQ_SDRPP_SOURCE_DIR)/build" -j

verify-usb-iq-sdr-sdrpp-source: build-usb-iq-sdr-sdrpp-source
	ctest --test-dir "$(USB_IQ_SDRPP_SOURCE_DIR)/build" --output-on-failure
	python3 "$(USB_IQ_SDRPP_SOURCE_DIR)/tools/smoke_server.py" \
		--sdrpp "$(SDRPP_BUILD_DIR)/sdrpp" \
		--module "$(USB_IQ_SDRPP_MODULE)"

install-usb-iq-sdr-sdrpp-source: build-usb-iq-sdr-sdrpp-source
	python3 "$(USB_IQ_SDRPP_SOURCE_DIR)/tools/configure_sdrpp.py" \
		--config "$(SDRPP_ROOT)/config.json" \
		--module "$(USB_IQ_SDRPP_MODULE)" --select

install-usb-iq-sdr-sdrpp-source-linux:
	"$(USB_IQ_SDRPP_SOURCE_DIR)/tools/install_linux.sh" \
		--sdrpp-source "$(SDRPP_SOURCE_DIR)" \
		--sdrpp-build "$(SDRPP_BUILD_DIR)" \
		--config "$(SDRPP_ROOT)/config.json"

uninstall-usb-iq-sdr-sdrpp-source:
	python3 "$(USB_IQ_SDRPP_SOURCE_DIR)/tools/configure_sdrpp.py" \
		--config "$(SDRPP_ROOT)/config.json" \
		--module "$(USB_IQ_SDRPP_MODULE)" --remove

run-usb-iq-sdr-sdrpp:
	"$(SDRPP_BIN)" -r "$(SDRPP_ROOT)"

build-usb-iq-sdr-s3-tone:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_DOCKER_CONTEXT="$(ESP_DOCKER_CONTEXT)" \
	ESP_IDF_BUILD_DIR="build/esp32s3-uac-tone" \
	ESP_IDF_SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.s3-tone.defaults" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/build_docker.sh

flash-usb-iq-sdr-s3-tone: check-port
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="build/esp32s3-uac-tone" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/flash.sh

verify-usb-iq-sdr-fpga-tone:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga verify-tone

build-usb-iq-sdr-fpga-tone:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga fit-tone

build-usb-iq-sdr-fpga-tone-rbf: build-usb-iq-sdr-fpga-tone
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga rbf-tone

program-usb-iq-sdr-fpga-tone-sram:
	$(MAKE) -C mcu-pilot/usb-iq-sdr/fpga program-tone-sram \
		PINMAP_APPROVED="$(FPGA_PINMAP_APPROVED)" \
		USB_BLASTER_CABLE="$(FPGA_USB_BLASTER_CABLE)"

build-usb-iq-sdr-s3-fpga-tone:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_DOCKER_CONTEXT="$(ESP_DOCKER_CONTEXT)" \
	ESP_IDF_BUILD_DIR="build/esp32s3-fpga-tone" \
	ESP_IDF_SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.fpga-tone.defaults" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/build_docker.sh

flash-usb-iq-sdr-s3-fpga-tone: check-port
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="build/esp32s3-fpga-tone" \
		./mcu-pilot/usb-iq-sdr/esp32s3/tools/flash.sh

build-usb-iq-sdr-isolation-gates: build-usb-iq-sdr-s3-tone \
	verify-usb-iq-sdr-fpga-tone build-usb-iq-sdr-fpga-tone-rbf \
	build-usb-iq-sdr-s3-fpga-tone

capture-usb-iq-sdr-s3-early:
	python3 mcu-pilot/usb-iq-sdr/esp32s3/tools/capture_early_usb.py \
		--port-glob "$(ESP_EARLY_PORT_GLOB)" --timeout "$(ESP_EARLY_TIMEOUT)"

verilator-fpga-e2e-capture:
	$(MAKE) -C mcu-pilot/fpga-ms9280-front-end verilator-e2e-capture

monitor: check-port
	python3 -m serial.tools.miniterm "$(ESP_PORT)" 115200 --raw

check-port:
	@test -n "$(ESP_PORT)" || \
		{ echo "Set ESP_PORT, e.g. make flash-v1 ESP_PORT=/dev/cu.usbmodem101" >&2; exit 2; }

LIVE_S3_SPI_BUILD_DIR ?= build/esp32s3-ms9280-spi-8m
LIVE_S3_SPI_DEFAULTS ?= sdkconfig.defaults;sdkconfig.spi.defaults

.PHONY: build-v1 verify-v1 flash-v1 build-v2 verify-v2 flash-v2 check-spi-link fixture-24k
build-v1: build-live-pcm5102-s3

verify-v1: verify-live-pcm5102-s3

flash-v1: flash-live-pcm5102-s3

build-v2:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" ESP_IDF_PLATFORM="$(ESP_IDF_PLATFORM)" \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_SPI_BUILD_DIR)" \
	ESP_IDF_SDKCONFIG_DEFAULTS="$(LIVE_S3_SPI_DEFAULTS)" \
	DREAM_LIVE_SPI_IQ=1 DREAM_LIVE_SIGNAL_RATE=48000 \
	DREAM_LIVE_IQ_RING_MS="$(LIVE_S3_IQ_RING_MS)" \
	DREAM_LIVE_PCM_RING_MS="$(LIVE_S3_PCM_RING_MS)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/build_docker.sh
	@$(MAKE) --no-print-directory verify-v2

verify-v2:
	DREAM_LIVE_SPI_IQ=1 DREAM_LIVE_SIGNAL_RATE=48000 \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_SPI_BUILD_DIR)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/verify_build.sh

flash-v2: check-port verify-v2
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(LIVE_S3_SPI_BUILD_DIR)" \
		./mcu-pilot/live-pcm5102-s3-firmware/tools/flash.sh

check-spi-link:
	$(MAKE) -C ms9280-2k-probe s3-link-check

fixture-24k:
	python3 mcu-pilot/tools/prepare_spyserver_fixture.py --output-rate 24000

LIVE_P4_DEFAULTS ?= sdkconfig.defaults
LIVE_PCM5102_BUILD_DIR ?= build/esp32p4-live-pcm5102
LIVE_24K_SIMD_BUILD_DIR ?= build/esp32p4-live-pcm5102-24k-simd
LIVE_FIXED_OFDM ?= 1
LIVE_FIXED_FEC ?= 1
LIVE_XHE_ERROR_CONCEALMENT ?= 1
LIVE_P4_FFT_REV1_REPAIR ?= 1
LIVE_SIGNAL_RATE ?= 48000
LIVE_IQ_RING_MS ?= 6000
LIVE_PCM_RING_MS ?= 4000

.PHONY: build-live-pcm5102 verify-live-pcm5102 flash-live-pcm5102 \
	build-live-pcm5102-24k-simd verify-live-pcm5102-24k-simd flash-live-pcm5102-24k-simd

build-live-pcm5102:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" \
	ESP_IDF_BUILD_DIR="$(LIVE_PCM5102_BUILD_DIR)" \
	ESP_IDF_SDKCONFIG_DEFAULTS="$(LIVE_P4_DEFAULTS)" \
	DREAM_FIXED_OFDM="$(LIVE_FIXED_OFDM)" \
	DREAM_FIXED_P4_FFT_REV1_REPAIR="$(LIVE_P4_FFT_REV1_REPAIR)" \
	DREAM_FIXED_FEC="$(LIVE_FIXED_FEC)" \
	DREAM_XHE_ERROR_CONCEALMENT="$(LIVE_XHE_ERROR_CONCEALMENT)" \
	DREAM_LIVE_SIGNAL_RATE="$(LIVE_SIGNAL_RATE)" \
	DREAM_LIVE_SPYSERVER_FREQUENCY="$(LIVE_SPYSERVER_FREQUENCY)" \
	DREAM_LIVE_IQ_RING_MS="$(LIVE_IQ_RING_MS)" \
	DREAM_LIVE_PCM_RING_MS="$(LIVE_PCM_RING_MS)" \
		./mcu-pilot/live-pcm5102-firmware/tools/build_docker.sh
	@$(MAKE) --no-print-directory verify-live-pcm5102

verify-live-pcm5102:
	ESP_IDF_IMAGE="$(ESP_IDF_IMAGE)" \
	ESP_IDF_PROJECT_DIR=mcu-pilot/live-pcm5102-firmware \
	ESP_IDF_APP_NAME=dream_live_pcm5102 \
	ESP_IDF_BUILD_DIR="$(LIVE_PCM5102_BUILD_DIR)" \
	DREAM_EXPECT_SIMD_FFT="$(LIVE_FIXED_OFDM)" \
	DREAM_EXPECT_P4_FFT_REV1_REPAIR="$(if $(filter 1,$(LIVE_FIXED_OFDM)),$(LIVE_P4_FFT_REV1_REPAIR),0)" \
	DREAM_EXPECT_SIMD_FEC="$(LIVE_FIXED_FEC)" \
		./mcu-pilot/tools/check_esp32p4_simd.sh

flash-live-pcm5102: check-port
	ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)" \
	ESP_IDF_BUILD_DIR="$(LIVE_PCM5102_BUILD_DIR)" \
		./mcu-pilot/live-pcm5102-firmware/tools/flash.sh

build-live-pcm5102-24k-simd:
	@$(MAKE) --no-print-directory build-live-pcm5102 \
		LIVE_SIGNAL_RATE=24000 LIVE_FIXED_OFDM=1 LIVE_FIXED_FEC=1 \
		LIVE_XHE_ERROR_CONCEALMENT=1 \
		LIVE_PCM5102_BUILD_DIR="$(LIVE_24K_SIMD_BUILD_DIR)"
	@$(MAKE) --no-print-directory verify-live-pcm5102-24k-simd

verify-live-pcm5102-24k-simd:
	@$(MAKE) --no-print-directory verify-live-pcm5102 \
		LIVE_SIGNAL_RATE=24000 LIVE_FIXED_OFDM=1 LIVE_FIXED_FEC=1 \
		LIVE_PCM5102_BUILD_DIR="$(LIVE_24K_SIMD_BUILD_DIR)"
	@cache="mcu-pilot/live-pcm5102-firmware/$(LIVE_24K_SIMD_BUILD_DIR)/CMakeCache.txt"; \
		grep -Eq '^DREAM_LIVE_SIGNAL_RATE:STRING=24000$$' "$$cache" && \
		grep -Eq '^DREAM_FIXED_OFDM:BOOL=(1|ON|TRUE|YES)$$' "$$cache" && \
		grep -Eq '^DREAM_FIXED_FEC:BOOL=(1|ON|TRUE|YES)$$' "$$cache" && \
		grep -Eq '^DREAM_XHE_ERROR_CONCEALMENT:BOOL=(1|ON|TRUE|YES)$$' "$$cache" || \
		{ echo "24k SIMD live profile check failed: $$cache" >&2; exit 1; }
	@echo "PASS: live profile is 24k SIMD OFDM/FEC with xHE error concealment"

flash-live-pcm5102-24k-simd: check-port verify-live-pcm5102-24k-simd
	@$(MAKE) --no-print-directory flash-live-pcm5102 \
		LIVE_PCM5102_BUILD_DIR="$(LIVE_24K_SIMD_BUILD_DIR)" \
		ESP_PORT="$(ESP_PORT)" ESP_BAUD="$(ESP_BAUD)"
