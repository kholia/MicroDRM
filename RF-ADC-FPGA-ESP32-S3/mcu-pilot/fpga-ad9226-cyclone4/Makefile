IMAGE ?= raetro/quartus:20.1
DOCKER ?= docker
PLATFORM ?= linux/amd64
USB_BLASTER_CABLE ?= usb-blaster
FPGA_PART ?= ep4ce622
QUARTUS_PGM ?= quartus_pgm
QUARTUS_CABLE ?= USB-Blaster [USB-0]
PINMAP_APPROVED ?= NO
ROOT := $(abspath ../..)
HERE := $(abspath .)
SOF_50 := build/50/ep4ce6_50.sof
JIC_50 := build/50/ep4ce6_50.jic
RBF_50 := build/50/ep4ce6_50.rbf

.PHONY: fit fit-27 fit-50 report verify-ddc-ram verify-leds verify rbf-50 jic-50 \
	detect-usb-blaster check-pinmap program-50-sram program-50-flash \
	program-50-flash-quartus clean

fit: fit-27 fit-50

fit-27:
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/fpga-ad9226-cyclone4/quartus \
		$(IMAGE) quartus_sh --flow compile ep4ce6_27

fit-50:
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/fpga-ad9226-cyclone4/quartus \
		$(IMAGE) quartus_sh --flow compile ep4ce6_50

report:
	@for clock in 27 50; do \
		echo "EP4CE6 $${clock} MHz reference"; \
		rg -n "Total logic elements|Total registers|Total memory bits|Embedded Multiplier|Worst-case setup slack|Slow 1200mV" \
			"build/$${clock}"/*.fit.summary "build/$${clock}"/*.sta.rpt 2>/dev/null || true; \
	done

verify-ddc-ram:
	mkdir -p build/verilator-ddc
	verilator --cc --exe --build -j 0 --top-module ms9280_ddc_24k \
		-Wall -Wno-fatal -Wno-DECLFILENAME -Wno-UNUSEDSIGNAL \
		-DCYCLONE_IV -GCIC_DECIMATION=625 -GCIC_STAGES=3 -GCIC_WIDTH=54 \
		-GCIC_OUTPUT_SHIFT=37 \
		--Mdir "$(HERE)/build/verilator-ddc" \
		-CFLAGS "-std=c++17 -O2 -DDDC_ADC_RATE=30000000.0 \
		-DDDC_OUTPUT_RATE=24000.0 -DDDC_TUNE_WORD=111382819u \
		-DDDC_CLOCKS_PER_OUTPUT=1250u" \
		-I"$(ROOT)/mcu-pilot/fpga-ms9280-front-end" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/ms9280_ddc_24k.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/sim/alta_mult_sim.sv" \
		"$(ROOT)/mcu-pilot/fpga-ms9280-front-end/sim/ms9280_ddc_24k_tb.cpp"
	build/verilator-ddc/Vms9280_ddc_24k

verify-leds:
	mkdir -p build/verilator-leds
	verilator --cc --exe --build -j 0 --top-module fpga_status_leds \
		-Wall -Wno-fatal -GWINDOW_BITS=3 -GHEARTBEAT_BIT=4 \
		--Mdir "$(HERE)/build/verilator-leds" \
		-CFLAGS "-std=c++17 -O2" \
		"$(HERE)/rtl/fpga_status_leds.sv" \
		"$(HERE)/sim/fpga_status_leds_tb.cpp"
	build/verilator-leds/Vfpga_status_leds

verify: verify-ddc-ram verify-leds

# The schematic-derived QSF is a proposed daughterboard wiring contract.  An
# explicit acknowledgement prevents an accidental burn before the real wiring
# has been checked against it.
check-pinmap:
	@test "$(PINMAP_APPROVED)" = "YES" || { \
		echo "Refusing to program: inspect quartus/board_io.qsf and re-run with PINMAP_APPROVED=YES" >&2; \
		exit 2; \
	}

detect-usb-blaster:
	@command -v openFPGALoader >/dev/null || { echo "openFPGALoader is not installed" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" --detect

rbf-50:
	@test -f "$(SOF_50)" || { echo "Missing $(SOF_50); run make fit-50 first" >&2; exit 2; }
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/fpga-ad9226-cyclone4 \
		$(IMAGE) quartus_cpf --option=bitstream_compression=off -c \
		$(SOF_50) $(RBF_50)

jic-50:
	@test -f "$(SOF_50)" || { echo "Missing $(SOF_50); run make fit-50 first" >&2; exit 2; }
	$(DOCKER) run --rm --platform $(PLATFORM) \
		-v "$(ROOT):/work" -w /work/mcu-pilot/fpga-ad9226-cyclone4 \
		$(IMAGE) quartus_cpf -c -d EPCS4 -s EP4CE6 \
		$(SOF_50) $(JIC_50)

# Volatile JTAG load.  The FPGA returns to its configuration-flash image after
# a power cycle.
program-50-sram: check-pinmap
	@test -f "$(RBF_50)" || { echo "Missing $(RBF_50); run make rbf-50 first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-m -r "$(RBF_50)"

# Persistent EPCS4 programming through openFPGALoader's EP4CE6E22
# spiOverJtag bridge.  The RBF is the flash payload; JIC is Quartus-specific.
program-50-flash: check-pinmap
	@test -f "$(RBF_50)" || { echo "Missing $(RBF_50); run make rbf-50 first" >&2; exit 2; }
	openFPGALoader -c "$(USB_BLASTER_CABLE)" --fpga-part "$(FPGA_PART)" \
		-f --verify -r "$(RBF_50)"

# Optional native Quartus Programmer alternative.
program-50-flash-quartus: check-pinmap
	@test -f "$(JIC_50)" || { echo "Missing $(JIC_50); run make jic-50 first" >&2; exit 2; }
	@command -v "$(QUARTUS_PGM)" >/dev/null || { echo "quartus_pgm is not installed on this host" >&2; exit 2; }
	"$(QUARTUS_PGM)" -c "$(QUARTUS_CABLE)" -m JTAG -o "P;$(JIC_50)"

clean:
	rm -rf build quartus/db quartus/incremental_db quartus/output_files
