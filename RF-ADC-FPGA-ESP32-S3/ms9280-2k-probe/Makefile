YOSYS ?= yosys
PYTHON ?= python3
BUILD_DIR ?= ../target/ms9280-2k-probe
DOCKER ?= docker
SUPRA_IMAGE ?= dhiru/supra@sha256:3ded81f06efd59215beeaaa013311891ea20debe4e26dcc4ce96eebc2fc55c36
SUPRA_BUILD_DIR ?= $(BUILD_DIR)/supra-agrv2kl64
SUPRA_DEVICE ?= AGRV2KL64
IVERILOG ?= iverilog
VVP ?= vvp
ESP_IDF_IMAGE ?= espressif/idf:release-v6.1

CAPTURE := $(abspath ms9280_2k_probe.v)
SPI := $(abspath ms9280_2k_spi.v)
S3_RTL := $(abspath ms9280_2k_s3.v)
CHECK := $(abspath check_netlist.py)
SUPRA_PROJECT ?= ms9280_2k_spi
SUPRA_RTL ?= $(SPI)
SUPRA_INPUTS := $(CAPTURE) $(SUPRA_RTL) supra/$(SUPRA_PROJECT).sdc supra/$(SUPRA_PROJECT).vex
SUPRA_RUN = $(DOCKER) run --rm --platform linux/amd64 --user "$$(id -u):$$(id -g)" \
	--env HOME=/tmp --volume "$(abspath $(SUPRA_BUILD_DIR)):/work"

.PHONY: check supra supra-q32 s3-link-check s3-firmware
.DELETE_ON_ERROR:
check: $(BUILD_DIR)/synth.json $(BUILD_DIR)/spi-synth.json
	cd "$(BUILD_DIR)" && $(PYTHON) "$(CHECK)"
	cd "$(BUILD_DIR)" && $(PYTHON) "$(CHECK)" --spi

supra: $(SUPRA_BUILD_DIR)/$(SUPRA_PROJECT).bin
	@awk '/Worst setup:/ { print; found = 1; if ($$3 + 0 < 0) exit 1 } \
		END { if (!found) exit 1 }' "$(SUPRA_BUILD_DIR)/alta_db/setup_summary.rpt"
	@awk '/Worst +hold:/ { print; found = 1; if ($$3 + 0 < 0) exit 1 } \
		END { if (!found) exit 1 }' "$(SUPRA_BUILD_DIR)/alta_db/hold_summary.rpt"
	@printf 'Supra fabric bitstream: %s\n' "$(abspath $<)"

supra-q32:
	$(MAKE) supra SUPRA_PROJECT=ms9280_2k_s3 SUPRA_RTL="$(S3_RTL)" \
		SUPRA_DEVICE=AGRV2KQ32 SUPRA_BUILD_DIR="$(BUILD_DIR)/supra-agrv2kq32"

s3-link-check: $(BUILD_DIR)/s3_link.vvp $(BUILD_DIR)/s3_link_check
	cd "$(BUILD_DIR)" && $(VVP) s3_link.vvp && ./s3_link_check

$(BUILD_DIR)/s3_link.vvp: $(S3_RTL) $(CAPTURE) sim/s3_link_tb.v | $(BUILD_DIR)
	$(IVERILOG) -g2012 -s s3_link_tb -o "$@" $^

$(BUILD_DIR)/s3_link_check: sim/s3_link_check.c s3-link/main/iq_packet.h | $(BUILD_DIR)
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 "$<" -o "$@"

s3-firmware: | $(BUILD_DIR)
	$(DOCKER) run --rm --platform linux/amd64 --user "$$(id -u):$$(id -g)" \
		--env HOME=/tmp --env IDF_TARGET=esp32s3 \
		--volume "$(CURDIR)/s3-link:/project:ro" \
		--volume "$(abspath $(BUILD_DIR)):/out" --workdir /out \
		"$(ESP_IDF_IMAGE)" idf.py -C /project -B /out/s3-firmware \
		-D SDKCONFIG=/out/s3-link.sdkconfig build

$(SUPRA_BUILD_DIR)/.setup: $(SUPRA_INPUTS) Makefile
	mkdir -p "$(@D)"
	cp $(SUPRA_INPUTS) "$(@D)/"
	$(SUPRA_RUN) "$(SUPRA_IMAGE)" --setup --design $(SUPRA_PROJECT) \
		--top_module $(SUPRA_PROJECT) --device $(SUPRA_DEVICE) --verilog $(notdir $(SUPRA_RTL) $(CAPTURE))
	touch "$@"

$(SUPRA_BUILD_DIR)/$(SUPRA_PROJECT).vqm: $(SUPRA_BUILD_DIR)/.setup
	$(SUPRA_RUN) --entrypoint /opt/supra/bin/af_map "$(SUPRA_IMAGE)" -TQd -v 1 -L map.log -c af_map.tcl
	test -s "$@"

$(SUPRA_BUILD_DIR)/$(SUPRA_PROJECT).bin: $(SUPRA_BUILD_DIR)/$(SUPRA_PROJECT).vqm
	$(SUPRA_RUN) "$(SUPRA_IMAGE)" --batch --mode NATIVE
	test -s "$@"
	@if grep -En '^(Error|Fatal):' "$(@D)/alta_logs/run.log"; then exit 1; fi

$(BUILD_DIR)/synth.json: $(CAPTURE) | $(BUILD_DIR)
	cd "$(BUILD_DIR)" && $(YOSYS) -Q -T -p 'read_verilog "$(CAPTURE)"; synth -top ms9280_2k_probe -flatten -lut 4; write_json synth.json' > synth.log

$(BUILD_DIR)/spi-synth.json: $(CAPTURE) $(SPI) | $(BUILD_DIR)
	cd "$(BUILD_DIR)" && $(YOSYS) -Q -T -p 'read_verilog "$(CAPTURE)" "$(SPI)"; synth -top ms9280_2k_spi -flatten -lut 4; write_json spi-synth.json' > spi-synth.log

$(BUILD_DIR):
	mkdir -p "$@"
