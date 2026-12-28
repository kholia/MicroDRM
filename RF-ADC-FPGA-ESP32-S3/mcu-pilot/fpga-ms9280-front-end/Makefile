IMAGE ?= dhiru/supra:latest
DOCKER ?= docker
VERILATOR ?= verilator
PROJECT ?= ms9280_frontend_probe
TOP ?= ms9280_frontend_probe
EXTRA_SOURCES ?=
BUILD_ROOT := build
SOURCES := $(PROJECT).v $(PROJECT).sdc $(PROJECT).vex $(PROJECT).asf \
	$(EXTRA_SOURCES)
VERILATOR_ROOT := $(BUILD_ROOT)/verilator
VERILATOR_OBJ := $(VERILATOR_ROOT)/obj_dir
VERILATOR_EXE := $(VERILATOR_OBJ)/V$(TOP)
VERILATOR_SOURCES := $(PROJECT).v sim/alta_mult_sim.sv sim/ms9280_frontend_tb.cpp
IQ_TOP := drm_iq_ingress
IQ_VERILATOR_OBJ := $(VERILATOR_ROOT)/iq_obj_dir
IQ_VERILATOR_EXE := $(IQ_VERILATOR_OBJ)/V$(IQ_TOP)
SPECTRUM_VERILATOR_OBJ := $(VERILATOR_ROOT)/spectrum_obj_dir
SPECTRUM_VERILATOR_EXE := $(SPECTRUM_VERILATOR_OBJ)/V$(IQ_TOP)
IQ_FIXTURE ?= ../assets/spyserver_778k_24k.cs8
IQ_VERILATOR_SOURCES := $(IQ_TOP).sv sim/drm_iq_replay_tb.cpp
SPECTRUM_SOURCES := $(IQ_TOP).sv sim/drm_iq_spectrum.cpp
FRAME_TOP := drm_frame_ingress
FRAME_VERILATOR_OBJ := $(VERILATOR_ROOT)/frame_obj_dir
FRAME_VERILATOR_EXE := $(FRAME_VERILATOR_OBJ)/V$(FRAME_TOP)
FRAME_REFERENCE := $(VERILATOR_ROOT)/reference/equalized.frames
FRAME_CANDIDATE := $(VERILATOR_ROOT)/candidate/equalized.frames
FRAME_EQUALIZER_INPUT := $(VERILATOR_ROOT)/candidate/equalized-q8.frames
FRAME_VERILATOR_SOURCES := $(FRAME_TOP).sv sim/drm_frame_replay_tb.cpp
FFT_TOP := drm_fft576_q15
FFT_VERILATOR_OBJ := $(VERILATOR_ROOT)/fft576_obj_dir
FFT_VERILATOR_EXE := $(FFT_VERILATOR_OBJ)/V$(FFT_TOP)
FFT_FIXED_DIR := ../components/dream_fixed
FFT_VERILATOR_SOURCES := $(FFT_TOP).sv drm_sine_q17_576.svh \
	sim/alta_mult_sim.sv sim/drm_fft576_tb.cpp $(FFT_FIXED_DIR)/dream_fixed.c
FFT_PINGPONG_TOP := drm_fft576_pingpong
FFT_PINGPONG_OBJ := $(VERILATOR_ROOT)/fft576_pingpong_obj_dir
FFT_PINGPONG_EXE := $(FFT_PINGPONG_OBJ)/V$(FFT_PINGPONG_TOP)
FFT_PINGPONG_SOURCES := $(FFT_PINGPONG_TOP).sv $(FFT_TOP).sv \
	drm_sine_q17_576.svh sim/alta_mult_sim.sv \
	sim/drm_fft576_pingpong_tb.cpp $(FFT_FIXED_DIR)/dream_fixed.c
CHANNEL_TOP := drm_channel_linear_freq_q15
CHANNEL_VERILATOR_OBJ := $(VERILATOR_ROOT)/channel_linear_obj_dir
CHANNEL_VERILATOR_EXE := $(CHANNEL_VERILATOR_OBJ)/V$(CHANNEL_TOP)
CHANNEL_REFERENCE_DIR := $(VERILATOR_ROOT)/reference/channel-linear
CHANNEL_PILOTS := $(CHANNEL_REFERENCE_DIR)/timepilots.frames
CHANNEL_REFERENCE := $(CHANNEL_REFERENCE_DIR)/channel.frames
CHANNEL_VERILATOR_SOURCES := $(CHANNEL_TOP).sv sim/drm_channel_linear_freq_tb.cpp
WIENER_TOP := drm_channel_wiener_fir_q15
WIENER_VERILATOR_OBJ := $(VERILATOR_ROOT)/channel_wiener_obj_dir
WIENER_VERILATOR_EXE := $(WIENER_VERILATOR_OBJ)/V$(WIENER_TOP)
WIENER_REFERENCE_DIR := $(VERILATOR_ROOT)/reference/channel-wiener
WIENER_PILOTS := $(WIENER_REFERENCE_DIR)/timepilots.frames
WIENER_PILOTS_F32 := $(WIENER_REFERENCE_DIR)/timepilotsfloat.frames
WIENER_COEFFICIENTS := $(WIENER_REFERENCE_DIR)/wienercoeff.frames
WIENER_REFERENCE := $(WIENER_REFERENCE_DIR)/channel.frames
WIENER_CANDIDATE := $(VERILATOR_ROOT)/candidate/channel-wiener-q7.frames
WIENER_VERILATOR_SOURCES := $(WIENER_TOP).sv sim/alta_mult_sim.sv \
	sim/drm_channel_wiener_fir_tb.cpp
EQUALIZER_TOP := drm_equalizer_q8
EQUALIZER_VERILATOR_OBJ := $(VERILATOR_ROOT)/equalizer_q8_obj_dir
EQUALIZER_VERILATOR_EXE := $(EQUALIZER_VERILATOR_OBJ)/V$(EQUALIZER_TOP)
EQUALIZER_DELAYED := $(WIENER_REFERENCE_DIR)/delayed.frames
EQUALIZER_CHANNEL_F32 := $(WIENER_REFERENCE_DIR)/channelfloat.frames
EQUALIZER_EXPECTED := $(WIENER_REFERENCE_DIR)/equalized.frames
EQUALIZER_CANDIDATE := $(VERILATOR_ROOT)/candidate/equalized-q8.frames
EQUALIZER_VERILATOR_SOURCES := $(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
	sim/drm_equalizer_q8_tb.cpp
PIPELINE_TOP := drm_equalized_pipeline
PIPELINE_VERILATOR_OBJ := $(VERILATOR_ROOT)/equalized_pipeline_obj_dir
PIPELINE_VERILATOR_EXE := $(PIPELINE_VERILATOR_OBJ)/V$(PIPELINE_TOP)
PIPELINE_CANDIDATE := $(VERILATOR_ROOT)/candidate/equalized-pipeline-q8.frames
PIPELINE_VERILATOR_SOURCES := $(PIPELINE_TOP).sv $(WIENER_TOP).sv \
	$(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
	sim/drm_equalized_pipeline_tb.cpp
LINK_TOP := drm_equalized_link
LINK_VERILATOR_OBJ := $(VERILATOR_ROOT)/equalized_link_obj_dir
LINK_VERILATOR_EXE := $(LINK_VERILATOR_OBJ)/V$(LINK_TOP)
LINK_CANDIDATE := $(VERILATOR_ROOT)/candidate/equalized-link-q8.frames
EQ_WIRE_HEADER := ../split-ofdm-s3/protocol/ofdm_wire.h
LINK_VERILATOR_SOURCES = $(LINK_TOP).sv $(PIPELINE_TOP).sv $(EQ_SPI_TOP).sv \
	$(WIENER_TOP).sv $(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
	sim/drm_equalized_pipeline_tb.cpp $(EQ_WIRE_HEADER)
DDC_TOP := ms9280_ddc_24k
DDC_VERILATOR_OBJ := $(VERILATOR_ROOT)/ddc24k_obj_dir
DDC_VERILATOR_EXE := $(DDC_VERILATOR_OBJ)/V$(DDC_TOP)
DDC_VERILATOR_SOURCES := $(DDC_TOP).sv agm_dds_q15.sv \
	drm_dds_q15_1024.svh sim/alta_mult_sim.sv \
	sim/ms9280_ddc_24k_tb.cpp
DDC_SPI_TOP := ddc_iq_spi_tx
DDC_SPI_VERILATOR_OBJ := $(VERILATOR_ROOT)/ddc_spi_obj_dir
DDC_SPI_VERILATOR_EXE := $(DDC_SPI_VERILATOR_OBJ)/V$(DDC_SPI_TOP)
DDC_SPI_VERILATOR_SOURCES := $(DDC_SPI_TOP).sv sim/ddc_iq_spi_tx_tb.cpp
CP_TOP := drm_mode_a_cp_framer
CP_VERILATOR_OBJ := $(VERILATOR_ROOT)/mode_a_cp_obj_dir
CP_VERILATOR_EXE := $(CP_VERILATOR_OBJ)/V$(CP_TOP)
CP_VERILATOR_SOURCES := $(CP_TOP).sv sim/alta_mult_sim.sv \
	sim/drm_mode_a_cp_framer_tb.cpp
MODE_A_FFT_TOP := drm_mode_a_fft_frontend
MODE_A_FFT_OBJ := $(VERILATOR_ROOT)/mode_a_fft_obj_dir
MODE_A_FFT_EXE := $(MODE_A_FFT_OBJ)/V$(MODE_A_FFT_TOP)
MODE_A_FFT_SOURCES := $(MODE_A_FFT_TOP).sv drm_iq_zero_if_hilbert_q15.sv $(CP_TOP).sv \
	$(FFT_PINGPONG_TOP).sv $(FFT_TOP).sv drm_sine_q17_576.svh \
	sim/alta_mult_sim.sv sim/drm_mode_a_fft_frontend_tb.cpp \
	$(FFT_FIXED_DIR)/dream_fixed.c
MODE_A_CAPTURE_OBJ := $(VERILATOR_ROOT)/mode_a_capture_obj_dir
MODE_A_CAPTURE_EXE := $(MODE_A_CAPTURE_OBJ)/V$(MODE_A_FFT_TOP)
MODE_A_CAPTURE_OUT := $(VERILATOR_ROOT)/candidate/mode-a-ofdm.frames
MODE_A_FIRST_BIN ?= 42
MODE_A_WINDOW_ADVANCE ?= 16
MODE_A_WARMUP_FRAMES ?= 108
FFT_SPI_LINK_TOP := drm_mode_a_fft_spi_link
FFT_SPI_LINK_OBJ := $(VERILATOR_ROOT)/mode_a_fft_spi_obj_dir
FFT_SPI_LINK_EXE := $(FFT_SPI_LINK_OBJ)/V$(FFT_SPI_LINK_TOP)
FFT_SPI_LINK_SOURCES := $(FFT_SPI_LINK_TOP).sv drm_equalized_spi_tx.sv \
	sim/drm_mode_a_fft_spi_link_tb.cpp $(EQ_WIRE_HEADER)
EQ_SPI_TOP := drm_equalized_spi_tx
EQ_SPI_VERILATOR_OBJ := $(VERILATOR_ROOT)/equalized_spi_obj_dir
EQ_SPI_VERILATOR_EXE := $(EQ_SPI_VERILATOR_OBJ)/V$(EQ_SPI_TOP)
EQ_SPI_VERILATOR_SOURCES := $(EQ_SPI_TOP).sv sim/drm_equalized_spi_tx_tb.cpp
SDL_CFLAGS := $(shell sdl2-config --cflags 2>/dev/null)
SDL_LIBS := $(shell sdl2-config --libs 2>/dev/null)

.PHONY: all ag10k ag16k fft576-ag10k fft576-ag16k equalized-link-ag16k \
	mode-a-fft-core-ag16k \
	mode-a-fft-production-ag16k \
	fft576-pingpong-ag10k clean report \
	channel-linear-ag10k channel-linear-ag16k \
	channel-wiener-ag10k channel-wiener-ag16k \
	equalizer-ag10k equalizer-ag16k \
	ddc-production-ag10k ddc-production-ag16k \
	verilator-lint verilator-build \
	verilator-smoke verilator-iq-replay verilator-spectrum verilator-golden \
	verilator-e2e-capture build-esp-emulator-e2e verilator-esp-e2e \
	verilator-esp-e2e-host-parity fpga-p4-pcm-hash verilator-fft576 \
	verilator-fft576-golden verilator-fft576-replay \
	verilator-fft576-pingpong evaluate-channel-profiles \
	verilator-channel-golden verilator-channel-linear \
	verilator-wiener-golden verilator-channel-wiener verilator-equalizer-q8 \
	verilator-equalized-pipeline verilator-equalized-pipeline-pcm \
	verilator-equalized-link verilator-equalized-link-pcm \
	verilator-equalized-link-p4 \
	verilator-equalized-spi verilator-equalizer-pcm verilator-ms9280-ddc \
	verilator-mode-a-cp verilator-mode-a-fft verilator-mode-a-fft-spi \
	verilator-mode-a-fft-capture verilator-mode-a-fft-pcm

# Supra's place-and-route tools share process-global state in this container.
# Keep the two device builds serial even if the caller supplies make -j.
.NOTPARALLEL:

all: ag10k ag16k

ag10k:
	$(MAKE) DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/ag10k build-one

ag16k:
	$(MAKE) DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/ag16k build-one

fft576-ag10k:
	$(MAKE) PROJECT=drm_fft576_probe TOP=drm_fft576_probe \
		EXTRA_SOURCES="drm_fft576_q15.sv drm_sine_q17_576.svh drm_fft576_probe.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/fft576-ag10k build-one

fft576-ag16k:
	$(MAKE) PROJECT=drm_fft576_probe TOP=drm_fft576_probe \
		EXTRA_SOURCES="drm_fft576_q15.sv drm_sine_q17_576.svh drm_fft576_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/fft576-ag16k build-one

fft576-pingpong-ag10k:
	$(MAKE) PROJECT=drm_fft576_pingpong_probe TOP=drm_fft576_pingpong_probe \
		EXTRA_SOURCES="drm_fft576_pingpong.sv drm_fft576_q15.sv drm_sine_q17_576.svh drm_fft576_pingpong_probe.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/fft576-pingpong-ag10k build-one

channel-linear-ag10k:
	$(MAKE) PROJECT=drm_channel_linear_freq_probe TOP=drm_channel_linear_freq_probe \
		EXTRA_SOURCES="drm_channel_linear_freq_q15.sv drm_channel_linear_freq_probe.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/channel-linear-ag10k build-one

channel-linear-ag16k:
	$(MAKE) PROJECT=drm_channel_linear_freq_probe TOP=drm_channel_linear_freq_probe \
		EXTRA_SOURCES="drm_channel_linear_freq_q15.sv drm_channel_linear_freq_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/channel-linear-ag16k build-one

channel-wiener-ag10k:
	$(MAKE) PROJECT=drm_channel_wiener_fir_probe TOP=drm_channel_wiener_fir_probe \
		EXTRA_SOURCES="drm_channel_wiener_fir_q15.sv drm_channel_wiener_fir_probe.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/channel-wiener-ag10k build-one

channel-wiener-ag16k:
	$(MAKE) PROJECT=drm_channel_wiener_fir_probe TOP=drm_channel_wiener_fir_probe \
		EXTRA_SOURCES="drm_channel_wiener_fir_q15.sv drm_channel_wiener_fir_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/channel-wiener-ag16k build-one

equalizer-ag10k:
	$(MAKE) PROJECT=drm_equalizer_probe TOP=drm_equalizer_probe \
		EXTRA_SOURCES="drm_equalizer_q8.sv drm_equalizer_probe.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/equalizer-ag10k build-one

equalizer-ag16k:
	$(MAKE) PROJECT=drm_equalizer_probe TOP=drm_equalizer_probe \
		EXTRA_SOURCES="drm_equalizer_q8.sv drm_equalizer_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/equalizer-ag16k build-one

equalized-link-ag16k:
	$(MAKE) PROJECT=drm_equalized_link_probe TOP=drm_equalized_link_probe \
		EXTRA_SOURCES="drm_channel_wiener_fir_q15.sv drm_equalizer_q8.sv drm_equalized_pipeline.sv drm_equalized_spi_tx.sv drm_equalized_link.sv drm_equalized_link_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/equalized-link-ag16k build-one

mode-a-fft-core-ag16k:
	$(MAKE) PROJECT=ms9280_mode_a_fft_probe TOP=ms9280_mode_a_fft_probe \
		EXTRA_SOURCES="ms9280_ddc_24k.sv agm_dds_q15.sv drm_dds_q15_1024.svh drm_iq_zero_if_hilbert_q15.sv drm_mode_a_cp_framer.sv drm_mode_a_fft_frontend.sv drm_fft576_pingpong.sv drm_fft576_q15.sv drm_sine_q17_576.svh ms9280_mode_a_fft_probe.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/mode-a-fft-core-ag16k build-one

mode-a-fft-production-ag16k:
	$(MAKE) PROJECT=ms9280_mode_a_fft_ag16k TOP=ms9280_mode_a_fft_ag16k \
		EXTRA_SOURCES="ms9280_ddc_24k.sv agm_dds_q15.sv drm_dds_q15_1024.svh drm_iq_zero_if_hilbert_q15.sv drm_mode_a_cp_framer.sv drm_mode_a_fft_frontend.sv drm_fft576_pingpong.sv drm_fft576_q15.sv drm_sine_q17_576.svh drm_equalized_spi_tx.sv drm_mode_a_fft_spi_link.sv ms9280_mode_a_fft_ag16k.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/mode-a-fft-production-ag16k build-one

ddc-production-ag10k:
	$(MAKE) PROJECT=ms9280_ddc_ag16k TOP=ms9280_ddc_ag16k \
		EXTRA_SOURCES="ms9280_ddc_24k.sv agm_dds_q15.sv drm_dds_q15_1024.svh ddc_iq_spi_tx.sv ms9280_ddc_ag16k.pre_map.asf" \
		DEVICE=AG10KL144 BUILD_DIR=$(BUILD_ROOT)/ddc-production-ag10k build-one

ddc-production-ag16k:
	$(MAKE) PROJECT=ms9280_ddc_ag16k TOP=ms9280_ddc_ag16k \
		EXTRA_SOURCES="ms9280_ddc_24k.sv agm_dds_q15.sv drm_dds_q15_1024.svh ddc_iq_spi_tx.sv ms9280_ddc_ag16k.pre_map.asf" \
		DEVICE=AG16KL144A BUILD_DIR=$(BUILD_ROOT)/ddc-production-ag16k build-one

.PHONY: build-one
build-one: $(BUILD_DIR)/$(PROJECT)_sram.prg
	@if grep -q '^Error:' "$(BUILD_DIR)/alta_logs/run.log"; then \
		echo "ERROR: Supra reported implementation errors in $(BUILD_DIR)/alta_logs/run.log" >&2; \
		grep '^Error:' "$(BUILD_DIR)/alta_logs/run.log" >&2; \
		exit 1; \
	fi
	@awk '/Worst setup:/ { found = 1; if ($$3 + 0 < 0) exit 1 } \
		END { if (!found) exit 2 }' "$(BUILD_DIR)/alta_db/setup_summary.rpt" || { \
		echo "ERROR: negative or missing post-route setup slack in $(BUILD_DIR)" >&2; \
		exit 1; \
	}
	@awk '/Worst  hold:/ { found = 1; if ($$3 + 0 < 0) exit 1 } \
		END { if (!found) exit 2 }' "$(BUILD_DIR)/alta_db/hold_summary.rpt" || { \
		echo "ERROR: negative or missing post-route hold slack in $(BUILD_DIR)" >&2; \
		exit 1; \
	}
	@echo "PASS: non-negative post-route setup and hold slack in $(BUILD_DIR)"

$(BUILD_DIR)/.setup: $(SOURCES)
	mkdir -p $(BUILD_DIR)
	cp $(SOURCES) $(BUILD_DIR)/
	$(DOCKER) run --rm --platform linux/amd64 \
		--user "$$(id -u):$$(id -g)" --env HOME=/tmp \
		--volume "$(CURDIR)/$(BUILD_DIR):/work" $(IMAGE) \
		--setup --design $(PROJECT) --top_module $(TOP) \
		--device $(DEVICE) --verilog $(PROJECT).v
	touch $@

$(BUILD_DIR)/$(PROJECT).vqm: $(BUILD_DIR)/.setup
	$(DOCKER) run --rm --platform linux/amd64 \
		--user "$$(id -u):$$(id -g)" --env HOME=/tmp \
		--volume "$(CURDIR)/$(BUILD_DIR):/work" \
		--entrypoint /opt/supra/bin/af_map $(IMAGE) \
		-TQd -v 1 -L map.log -c af_map.tcl
	# Native Supra's older VQM reader rejects Yosys escaped ROM identifiers
	# containing ':' even though they are legal Verilog. Rename only those
	# generated identifiers; this does not alter logic or memory contents.
	perl -pi -e 's{\\\$$auto\$$proc_rom\.cc:155:do_switch\$$([0-9]+)}{rom_$$1}g' $@
	test -s $@

$(BUILD_DIR)/$(PROJECT)_sram.prg: $(BUILD_DIR)/$(PROJECT).vqm
	$(DOCKER) run --rm --platform linux/amd64 \
		--user "$$(id -u):$$(id -g)" --env HOME=/tmp \
		--volume "$(CURDIR)/$(BUILD_DIR):/work" $(IMAGE) \
		--batch --mode NATIVE
	test -s $@

report:
	@sh tools/summarize_reports.sh $(BUILD_ROOT)

verilator-lint:
	$(VERILATOR) --lint-only --top-module $(TOP) -Wall -Wno-fatal \
		-Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		$(PROJECT).v sim/alta_mult_sim.sv

$(VERILATOR_EXE): $(VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(TOP) \
		-Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		--Mdir "$(abspath $(VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" \
		$(PROJECT).v sim/alta_mult_sim.sv \
		"$(abspath sim/ms9280_frontend_tb.cpp)"

verilator-build: $(VERILATOR_EXE)

$(CP_VERILATOR_EXE): $(CP_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(CP_TOP) \
		-Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		-Wno-WIDTHEXPAND -Wno-WIDTHTRUNC \
		--Mdir "$(abspath $(CP_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" \
		$(CP_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_mode_a_cp_framer_tb.cpp)"

verilator-mode-a-cp: $(CP_VERILATOR_EXE)
	$(CP_VERILATOR_EXE) $(VERILATOR_ROOT)/reference/fft576/input-s16.iq24

$(MODE_A_FFT_EXE): $(MODE_A_FFT_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(MODE_A_FFT_TOP) \
		-GCARRIER_FIRST_BIN=$(MODE_A_FIRST_BIN) \
		-GFFT_WINDOW_ADVANCE=$(MODE_A_WINDOW_ADVANCE) \
		-Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		-Wno-WIDTHEXPAND -Wno-WIDTHTRUNC \
		--Mdir "$(abspath $(MODE_A_FFT_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -I$(abspath $(FFT_FIXED_DIR)/include)" \
		$(MODE_A_FFT_TOP).sv drm_iq_zero_if_hilbert_q15.sv $(CP_TOP).sv $(FFT_PINGPONG_TOP).sv \
		$(FFT_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_mode_a_fft_frontend_tb.cpp)" \
		"$(abspath $(FFT_FIXED_DIR)/dream_fixed.c)"

verilator-mode-a-fft: $(MODE_A_FFT_EXE)
	$(MODE_A_FFT_EXE)

$(MODE_A_CAPTURE_EXE): $(MODE_A_FFT_TOP).sv drm_iq_zero_if_hilbert_q15.sv $(CP_TOP).sv \
		$(FFT_PINGPONG_TOP).sv $(FFT_TOP).sv sim/alta_mult_sim.sv \
		sim/drm_mode_a_fft_capture.cpp $(EQ_WIRE_HEADER)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(MODE_A_FFT_TOP) \
		-GCARRIER_FIRST_BIN=$(MODE_A_FIRST_BIN) \
		-GFFT_WINDOW_ADVANCE=$(MODE_A_WINDOW_ADVANCE) \
		-Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		-Wno-WIDTHEXPAND -Wno-WIDTHTRUNC \
		--Mdir "$(abspath $(MODE_A_CAPTURE_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -I$(abspath ../split-ofdm-s3/protocol)" \
		$(MODE_A_FFT_TOP).sv drm_iq_zero_if_hilbert_q15.sv $(CP_TOP).sv $(FFT_PINGPONG_TOP).sv \
		$(FFT_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_mode_a_fft_capture.cpp)"

verilator-mode-a-fft-capture: $(MODE_A_CAPTURE_EXE)
	mkdir -p $(dir $(MODE_A_CAPTURE_OUT))
	$(MODE_A_CAPTURE_EXE) $(VERILATOR_ROOT)/reference/fft576/input-s16.iq24 \
		$(MODE_A_CAPTURE_OUT) $(MODE_A_WARMUP_FRAMES)

verilator-mode-a-fft-pcm: verilator-mode-a-fft-capture
	./tools/verify_mode_a_pcm_parity.sh $(MODE_A_CAPTURE_OUT)

$(FFT_SPI_LINK_EXE): $(FFT_SPI_LINK_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(FFT_SPI_LINK_TOP) \
		-GWARMUP_FRAMES=0 \
		-Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM \
		-Wno-WIDTHEXPAND -Wno-WIDTHTRUNC \
		--Mdir "$(abspath $(FFT_SPI_LINK_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -I$(abspath ../split-ofdm-s3/protocol)" \
		$(FFT_SPI_LINK_TOP).sv drm_equalized_spi_tx.sv \
		"$(abspath sim/drm_mode_a_fft_spi_link_tb.cpp)"

verilator-mode-a-fft-spi: $(FFT_SPI_LINK_EXE)
	$(FFT_SPI_LINK_EXE)

verilator-smoke: verilator-lint $(VERILATOR_EXE)
	$(VERILATOR_EXE)

$(IQ_VERILATOR_EXE): $(IQ_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(IQ_TOP) -Wall \
		-Wno-DECLFILENAME --Mdir "$(abspath $(IQ_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(IQ_TOP).sv \
		"$(abspath sim/drm_iq_replay_tb.cpp)"

verilator-iq-replay: $(IQ_VERILATOR_EXE)
	test -s "$(IQ_FIXTURE)"
	$(IQ_VERILATOR_EXE) "$(IQ_FIXTURE)"

$(FFT_VERILATOR_EXE): $(FFT_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(FFT_TOP) -Wall \
		-Wno-fatal -I$(CURDIR) --Mdir "$(abspath $(FFT_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -I$(abspath $(FFT_FIXED_DIR)/include)" \
		$(FFT_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_fft576_tb.cpp)" \
		"$(abspath $(FFT_FIXED_DIR)/dream_fixed.c)"

verilator-fft576: $(FFT_VERILATOR_EXE)
	$(FFT_VERILATOR_EXE)

$(FFT_PINGPONG_EXE): $(FFT_PINGPONG_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(FFT_PINGPONG_TOP) -Wall \
		-Wno-fatal -I$(CURDIR) --Mdir "$(abspath $(FFT_PINGPONG_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -I$(abspath $(FFT_FIXED_DIR)/include)" \
		$(FFT_PINGPONG_TOP).sv $(FFT_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_fft576_pingpong_tb.cpp)" \
		"$(abspath $(FFT_FIXED_DIR)/dream_fixed.c)"

verilator-fft576-pingpong: $(FFT_PINGPONG_EXE)
	$(FFT_PINGPONG_EXE)

verilator-fft576-replay: $(FFT_VERILATOR_EXE)
	$(FFT_VERILATOR_EXE) \
		$(VERILATOR_ROOT)/reference/fft576/prefft.frames \
		$(VERILATOR_ROOT)/reference/fft576/ofdm.frames \
		$${FFT_CAPTURE_FRAMES:-64}

verilator-fft576-golden:
	SPLIT_HOST_FIXED_OFDM=1 \
		../split-ofdm-s3/tools/build_host.sh
	./tools/generate_fft576_golden.sh

evaluate-channel-profiles:
	../split-ofdm-s3/tools/build_host.sh
	$(MAKE) -C ../.. build-qualification-runner
	./tools/evaluate_channel_profiles.sh

verilator-channel-golden:
	../split-ofdm-s3/tools/build_host.sh
	./tools/generate_channel_golden.sh

verilator-wiener-golden:
	../split-ofdm-s3/tools/build_host.sh
	./tools/generate_wiener_golden.sh

$(CHANNEL_VERILATOR_EXE): $(CHANNEL_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(CHANNEL_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(CHANNEL_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(CHANNEL_TOP).sv \
		"$(abspath sim/drm_channel_linear_freq_tb.cpp)"

verilator-channel-linear: $(CHANNEL_VERILATOR_EXE)
	test -s "$(CHANNEL_PILOTS)"
	test -s "$(CHANNEL_REFERENCE)"
	$(CHANNEL_VERILATOR_EXE) "$(CHANNEL_PILOTS)" "$(CHANNEL_REFERENCE)"

$(WIENER_VERILATOR_EXE): $(WIENER_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(WIENER_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(WIENER_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(WIENER_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_channel_wiener_fir_tb.cpp)"

verilator-channel-wiener: $(WIENER_VERILATOR_EXE)
	test -s "$(WIENER_PILOTS_F32)"
	test -s "$(WIENER_COEFFICIENTS)"
	test -s "$(EQUALIZER_CHANNEL_F32)"
	$(WIENER_VERILATOR_EXE) "$(WIENER_PILOTS_F32)" \
		"$(WIENER_COEFFICIENTS)" "$(WIENER_REFERENCE)" \
		"$(EQUALIZER_CHANNEL_F32)" "$(WIENER_CANDIDATE)"

$(EQUALIZER_VERILATOR_EXE): $(EQUALIZER_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)/candidate
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(EQUALIZER_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(EQUALIZER_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_equalizer_q8_tb.cpp)"

verilator-equalizer-q8: verilator-channel-wiener $(EQUALIZER_VERILATOR_EXE)
	test -s "$(EQUALIZER_DELAYED)"
	test -s "$(WIENER_REFERENCE)"
	test -s "$(EQUALIZER_EXPECTED)"
	$(EQUALIZER_VERILATOR_EXE) "$(EQUALIZER_DELAYED)" \
		"$(WIENER_CANDIDATE)" "$(EQUALIZER_EXPECTED)" \
		"$(EQUALIZER_CANDIDATE)"

verilator-equalizer-pcm: verilator-equalizer-q8
	./tools/verify_host_pcm_parity.sh "$(EQUALIZER_CANDIDATE)"

$(PIPELINE_VERILATOR_EXE): $(PIPELINE_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)/candidate
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(PIPELINE_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(PIPELINE_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(PIPELINE_TOP).sv $(WIENER_TOP).sv \
		$(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_equalized_pipeline_tb.cpp)"

# One RTL instance now owns the history-row RAM, Wiener channel estimator and
# equalizer schedule.  This catches integration/backpressure bugs that cannot
# be seen by chaining three independent executables.
verilator-equalized-pipeline: $(PIPELINE_VERILATOR_EXE)
	test -s "$(WIENER_PILOTS_F32)"
	test -s "$(WIENER_COEFFICIENTS)"
	test -s "$(EQUALIZER_DELAYED)"
	$(PIPELINE_VERILATOR_EXE) "$(WIENER_PILOTS_F32)" \
		"$(WIENER_COEFFICIENTS)" "$(EQUALIZER_DELAYED)" \
		"$(EQUALIZER_EXPECTED)" "$(EQUALIZER_CHANNEL_F32)" \
		"$(PIPELINE_CANDIDATE)"

verilator-equalized-pipeline-pcm: verilator-equalized-pipeline
	./tools/verify_host_pcm_parity.sh "$(PIPELINE_CANDIDATE)"

$(LINK_VERILATOR_EXE): $(LINK_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)/candidate
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(LINK_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(LINK_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2 -DDREAM_EQUALIZED_LINK_TB -I$(abspath ../split-ofdm-s3/protocol)" \
		$(LINK_TOP).sv $(PIPELINE_TOP).sv $(EQ_SPI_TOP).sv $(WIENER_TOP).sv \
		$(EQUALIZER_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/drm_equalized_pipeline_tb.cpp)"

# Reconstruct every cell from sampled SPI edges, validate DEQ1/CRC, then
# convert only at the simulated S3 boundary to the established F32 capture.
verilator-equalized-link: $(LINK_VERILATOR_EXE)
	$(LINK_VERILATOR_EXE) "$(WIENER_PILOTS_F32)" \
		"$(WIENER_COEFFICIENTS)" "$(EQUALIZER_DELAYED)" \
		"$(EQUALIZER_EXPECTED)" "$(EQUALIZER_CHANNEL_F32)" \
		"$(LINK_CANDIDATE)"

verilator-equalized-link-pcm: verilator-equalized-link
	./tools/verify_host_pcm_parity.sh "$(LINK_CANDIDATE)"

# Strongest connected gate available today: sample actual SPI mode-0 edges,
# reconstruct/CRC-check DEQ1 at the MCU boundary, and run the resulting frames
# through emulated P4 demap/FEC/FDK.  A dedicated build directory prevents an
# older embedded capture from being reused by CMake.
verilator-equalized-link-p4: verilator-equalized-link-pcm
	DREAM_E2E_CAPTURE="$(abspath $(LINK_CANDIDATE))" \
	ESP_IDF_BUILD_DIR=build/esp32p4-equalized-link \
	REQUIRE_HOST_FDK_PARITY=1 ./esp-emulator-p4/tools/run.sh

$(EQ_SPI_VERILATOR_EXE): $(EQ_SPI_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(EQ_SPI_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(EQ_SPI_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(EQ_SPI_TOP).sv \
		"$(abspath sim/drm_equalized_spi_tx_tb.cpp)"

verilator-equalized-spi: $(EQ_SPI_VERILATOR_EXE)
	$(EQ_SPI_VERILATOR_EXE)

$(DDC_VERILATOR_EXE): $(DDC_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(DDC_TOP) -Wall \
		-Wno-fatal --Wno-DECLFILENAME --Wno-UNUSEDSIGNAL \
		--Mdir "$(abspath $(DDC_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(DDC_TOP).sv sim/alta_mult_sim.sv \
		"$(abspath sim/ms9280_ddc_24k_tb.cpp)"

$(DDC_SPI_VERILATOR_EXE): $(DDC_SPI_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(DDC_SPI_TOP) -Wall \
		-Wno-fatal --Mdir "$(abspath $(DDC_SPI_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(DDC_SPI_TOP).sv \
		"$(abspath sim/ddc_iq_spi_tx_tb.cpp)"

verilator-ms9280-ddc: $(DDC_VERILATOR_EXE) $(DDC_SPI_VERILATOR_EXE)
	$(DDC_VERILATOR_EXE)
	$(DDC_SPI_VERILATOR_EXE)

$(SPECTRUM_VERILATOR_EXE): $(SPECTRUM_SOURCES)
	command -v sdl2-config >/dev/null
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(IQ_TOP) -Wall \
		-Wno-DECLFILENAME --Mdir "$(abspath $(SPECTRUM_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2 $(SDL_CFLAGS)" \
		-LDFLAGS "$(SDL_LIBS) -framework OpenGL" $(IQ_TOP).sv \
		"$(abspath sim/drm_iq_spectrum.cpp)"

verilator-spectrum: $(SPECTRUM_VERILATOR_EXE)
	test -s "$(IQ_FIXTURE)"
	$(SPECTRUM_VERILATOR_EXE) "$(IQ_FIXTURE)"

verilator-golden:
	./tools/generate_golden.sh

$(FRAME_VERILATOR_EXE): $(FRAME_VERILATOR_SOURCES)
	mkdir -p $(VERILATOR_ROOT)
	$(VERILATOR) --cc --exe --build -j 0 --top-module $(FRAME_TOP) -Wall \
		-Wno-DECLFILENAME --Mdir "$(abspath $(FRAME_VERILATOR_OBJ))" \
		-CFLAGS "-std=c++17 -O2" $(FRAME_TOP).sv \
		"$(abspath sim/drm_frame_replay_tb.cpp)"

# Replay the actual fixed-point Wiener + equalizer RTL output through the
# FPGA's backpressured frame transport before embedding it in MCU flash.
verilator-e2e-capture: verilator-equalizer-q8 $(FRAME_VERILATOR_EXE)
	$(FRAME_VERILATOR_EXE) "$(FRAME_EQUALIZER_INPUT)" "$(FRAME_CANDIDATE)"
	./tools/compare_equalized.py "$(FRAME_EQUALIZER_INPUT)" "$(FRAME_CANDIDATE)" \
		--absolute 0 --relative 0

build-esp-emulator-e2e: verilator-e2e-capture
	./esp-emulator-p4/tools/build_docker.sh

verilator-esp-e2e: verilator-e2e-capture
	./esp-emulator-p4/tools/run.sh

# Strict gate: build vendored FDK with one portable arithmetic profile on the
# host and require its final PCM to be bit-identical to emulated RISC-V P4.
verilator-esp-e2e-host-parity: verilator-e2e-capture
	./tools/verify_host_pcm_parity.sh "$(FRAME_CANDIDATE)"
	REQUIRE_HOST_FDK_PARITY=1 ./esp-emulator-p4/tools/run.sh

# Today's deterministic acceptance gate. ESP32-S3 is not supported by
# esp-emu; P4 exercises the same portable FDK and Dream equalized-frame API.
fpga-p4-pcm-hash: verilator-equalized-link-p4

clean:
	rm -rf -- $(BUILD_ROOT)
