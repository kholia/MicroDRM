IMAGE ?= raetro/quartus:20.1
DOCKER ?= docker
PLATFORM ?= linux/amd64
USB_BLASTER_CABLE ?= usb-blaster
FPGA_PART ?= ep4ce622
PINMAP_APPROVED ?= NO
ROOT := $(abspath ../../..)
HERE := $(abspath .)
SOF := build/50/usb_iq_50.sof
RBF := build/50/usb_iq_50.rbf
TONE_SOF := build/tone-50/usb_i2s_tone_50.sof
TONE_RBF := build/tone-50/usb_i2s_tone_50.rbf
PANORAMA_SOF := build/panorama-50/usb_iq_panorama_50.sof
PANORAMA_RBF := build/panorama-50/usb_iq_panorama_50.rbf

.PHONY: verify verify-i2s verify-ddc verify-filter verify-panorama-filter \
	verify-tune verify-tone check-pinmap check-panorama-pinmap \
	check-tone-pinmap fit fit-panorama fit-tone report report-panorama \
	report-tone rbf rbf-panorama rbf-tone detect program-sram program-flash \
	program-panorama-sram program-panorama-flash program-tone-sram clean

verify-i2s:
	mkdir -p build/verilator-i2s
	verilator --cc --exe --build -j 0 --top-module iq_i2s_tx \
		-Wall -Wno-fatal --Mdir "$(HERE)/build/verilator-i2s" \
		-CFLAGS "-std=c++17 -O2" \
		"$(HERE)/rtl/iq_i2s_tx.sv" "$(HERE)/sim/iq_i2s_tx_tb.cpp"
	build/verilator-i2s/Viq_i2s_tx

verify-ddc:
	mkdir -p build/verilator-ddc
	verilator --cc --exe --build -j 0 --top-module ad9226_ddc_48k \
		-Wall -Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL \
		-DCYCLONE_IV -GADC_WIDTH=12 -GCIC_DECIMATION=625 \
		-GCIC_STAGES=5 -GCIC_WIDTH=74 -GCIC_OUTPUT_SHIFT=55 \
		--Mdir "$(HERE)/build/verilator-ddc" \
		-CFLAGS "-std=c++17 -O2 -DDDC_ADC_RATE=30000000.0 \
		-DDDC_OUTPUT_RATE=48000.0 -DDDC_TUNE_WORD=113387137u \
		-DDDC_CLOCKS_PER_OUTPUT=625u -DDDC_CIC_ONLY=1" \
		-I"$(ROOT)/mcu-pilot/fpga-ms9280-front-end" \
		"$(HERE)/rtl/ad9226_ddc_48k.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/ms9280_ddc_24k.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/sim/alta_mult_sim.sv" \
		"$(HERE)/sim/usb_iq_ddc_tb.cpp"
	build/verilator-ddc/Vad9226_ddc_48k

verify-filter:
	mkdir -p build/verilator-filter
	verilator --cc --exe --build -j 0 --top-module complex_channel_fir_63 \
		-Wall -Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDPARAM \
		-DCYCLONE_IV \
		--Mdir "$(HERE)/build/verilator-filter" \
		-CFLAGS "-std=c++17 -O2" \
		-I"$(ROOT)/mcu-pilot/fpga-ms9280-front-end" \
		"$(HERE)/rtl/complex_channel_fir_63.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/ms9280_ddc_24k.sv" \
		"$(HERE)/sim/complex_channel_fir_tb.cpp"
	build/verilator-filter/Vcomplex_channel_fir_63

verify-panorama-filter:
	mkdir -p build/verilator-panorama-filter
	verilator --cc --exe --build -j 0 --top-module complex_channel_fir_63 \
		-Wall -Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDPARAM \
		-DCYCLONE_IV -GPANORAMA_MODE=1 \
		--Mdir "$(HERE)/build/verilator-panorama-filter" \
		-CFLAGS "-std=c++17 -O2 -DPANORAMA_MODE=1" \
		-I"$(ROOT)/mcu-pilot/fpga-ms9280-front-end" \
		"$(HERE)/rtl/complex_channel_fir_63.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/ms9280_ddc_24k.sv" \
		"$(HERE)/sim/complex_channel_fir_tb.cpp"
	build/verilator-panorama-filter/Vcomplex_channel_fir_63

verify-tune:
	mkdir -p build/verilator-tune
	verilator --cc --exe --build -j 0 --top-module uart_tune_rx \
		-Wall -Wno-fatal --Mdir "$(HERE)/build/verilator-tune" \
		-CFLAGS "-std=c++17 -O2" \
		"$(HERE)/rtl/uart_tune_rx.sv" \
		"$(HERE)/sim/uart_tune_rx_tb.cpp"
	build/verilator-tune/Vuart_tune_rx

verify: verify-i2s verify-ddc verify-filter verify-panorama-filter verify-tune

check-pinmap:
	python3 tools/check_pin_report.py build/50/usb_iq_50.pin \
		'adc_ground_guard[0]=30,input' 'adc_ground_guard[1]=31,input' \
		's3_data=38,output' 's3_bclk=39,output' 's3_ws=42,output' \
		'clock_locked=43,output' 'tune_uart_rx=44,input' \
		'adc_clk_out=106,output'

check-panorama-pinmap:
	python3 tools/check_pin_report.py build/panorama-50/usb_iq_panorama_50.pin \
		'adc_ground_guard[0]=30,input' 'adc_ground_guard[1]=31,input' \
		's3_data=38,output' 's3_bclk=39,output' 's3_ws=42,output' \
		'clock_locked=43,output' 'tune_uart_rx=44,input' \
		'adc_clk_out=106,output'

check-tone-pinmap:
	python3 tools/check_pin_report.py build/tone-50/usb_i2s_tone_50.pin \
		'adc_ground_guard[0]=30,input' 'adc_ground_guard[1]=31,input' \
		's3_data=38,output' 's3_bclk=39,output' 's3_ws=42,output' \
		'clock_locked=43,output'

verify-tone:
	mkdir -p build/verilator-tone
	verilator --cc --exe --build -j 0 --top-module fpga_i2s_tone_core \
		-Wall -Wno-fatal -Wno-DECLFILENAME \
		--Mdir "$(HERE)/build/verilator-tone" \
		-CFLAGS "-std=c++17 -O2" \
		"$(HERE)/rtl/fpga_i2s_tone_ep4ce6_50.sv" \
		"$(HERE)/rtl/iq_i2s_tx.sv" \
		"$(HERE)/sim/fpga_i2s_tone_tb.cpp"
	build/verilator-tone/Vfpga_i2s_tone_core

fit:
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga/quartus \
		$(IMAGE) quartus_sh --flow compile usb_iq_50

fit-panorama:
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga/quartus \
		$(IMAGE) quartus_sh --flow compile usb_iq_panorama_50

fit-tone:
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga/quartus \
		$(IMAGE) quartus_sh --flow compile usb_i2s_tone_50

report:
	rg -n "Total logic elements|Total registers|Total memory bits|Embedded Multiplier|Worst-case setup slack|Slow 1200mV" \
		build/50/*.fit.summary build/50/*.sta.rpt 2>/dev/null || true

report-panorama:
	rg -n "Total logic elements|Total registers|Total memory bits|Embedded Multiplier|Worst-case setup slack|Slow 1200mV" \
		build/panorama-50/*.fit.summary build/panorama-50/*.sta.rpt 2>/dev/null || true

report-tone:
	rg -n "Total logic elements|Total registers|Total memory bits|Embedded Multiplier|Worst-case setup slack" \
		build/tone-50/*.fit.summary build/tone-50/*.sta.rpt 2>/dev/null || true

rbf:
	@test -f "$(SOF)" || { echo "Missing $(SOF); run make fit first" >&2; exit 2; }
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga \
		$(IMAGE) quartus_cpf --option=bitstream_compression=off -c $(SOF) $(RBF)

rbf-panorama:
	@test -f "$(PANORAMA_SOF)" || { echo "Missing $(PANORAMA_SOF); run make fit-panorama first" >&2; exit 2; }
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga \
		$(IMAGE) quartus_cpf --option=bitstream_compression=off \
		-c $(PANORAMA_SOF) $(PANORAMA_RBF)

rbf-tone:
	@test -f "$(TONE_SOF)" || { echo "Missing $(TONE_SOF); run make fit-tone first" >&2; exit 2; }
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/usb-iq-sdr/fpga \
		$(IMAGE) quartus_cpf --option=bitstream_compression=off \
		-c $(TONE_SOF) $(TONE_RBF)

detect:
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" --detect

program-sram: check-pinmap
	@test "$(PINMAP_APPROVED)" = "YES" || { echo "Set PINMAP_APPROVED=YES after checking wiring" >&2; exit 2; }
	@test -f "$(RBF)" || { echo "Missing $(RBF); run make rbf first" >&2; exit 2; }
	# Do not pass openFPGALoader -r here: it resets the FPGA after loading and
	# discards the volatile SRAM configuration that was just programmed.
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" -m "$(RBF)"

# Persist the already-qualified IQ RBF in the board's EPCS4 configuration
# flash.  Here -r is intentional: after verification it makes the Cyclone load
# the new image from EPCS4, rather than erasing a volatile test configuration.
program-flash: check-pinmap
	@test "$(PINMAP_APPROVED)" = "YES" || { echo "Set PINMAP_APPROVED=YES after checking wiring" >&2; exit 2; }
	@test -f "$(RBF)" || { echo "Missing $(RBF); run make rbf first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-f --verify -r "$(RBF)"

program-panorama-sram: check-panorama-pinmap
	@test "$(PINMAP_APPROVED)" = "YES" || { echo "Set PINMAP_APPROVED=YES after checking wiring" >&2; exit 2; }
	@test -f "$(PANORAMA_RBF)" || { echo "Missing $(PANORAMA_RBF); run make rbf-panorama first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-m "$(PANORAMA_RBF)"

program-panorama-flash: check-panorama-pinmap
	@test "$(PINMAP_APPROVED)" = "YES" || { echo "Set PINMAP_APPROVED=YES after checking wiring" >&2; exit 2; }
	@test -f "$(PANORAMA_RBF)" || { echo "Missing $(PANORAMA_RBF); run make rbf-panorama first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-f --verify -r "$(PANORAMA_RBF)"

program-tone-sram: check-tone-pinmap
	@test "$(PINMAP_APPROVED)" = "YES" || { echo "Set PINMAP_APPROVED=YES after checking wiring" >&2; exit 2; }
	@test -f "$(TONE_RBF)" || { echo "Missing $(TONE_RBF); run make rbf-tone first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-m "$(TONE_RBF)"

clean:
	rm -rf build quartus/db quartus/incremental_db quartus/output_files
