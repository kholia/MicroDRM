# AD9226 + Cyclone IV DRM front end

This is an isolated Cyclone IV port of the autonomous DRM Mode-A front end.
It does not alter the timing-closed AGM design. The intended hardware path is:

```text
AD9226 (12-bit parallel) -> EP4CE6E22 -> DFT1 SPI -> ESP32-S3
```

The FPGA performs the 778 kHz NCO/mixer, 30 MS/s to 24 ksps decimation,
Mode-A timing acquisition, 576-point Q15 FFT, and CRC-protected DFT1 transport. The ESP32-S3
continues at the existing DFT1 boundary with pilot/channel estimation, DRM
demapping/FEC, xHE-AAC and PCM5102A output.

The FPGA is configured independently through JTAG. This target therefore has
dedicated `s3_dclk`, `s3_data`, and active-low `s3_cs_n` outputs and does not
include the S3 passive-serial loader or its pin handoff.

## ADC contract

- Set AD9226 `DRVDD` to 3.3 V; never present 5-V digital outputs to Cyclone IV.
- Route all twelve data bits and `OTR`. The 6K profile deliberately uses the
  upper ten sample bits; the bottom two inputs and `OTR` are currently not
  consumed by the packet datapath. Keeping them on the PCB leaves room for a
  later 12-bit build or diagnostics without a board spin.
- The default is straight-binary ADC output. Set `ADC_TWOS_COMPLEMENT=1` in the
  common top-level instance if the board straps the AD9226 for two's complement.
- The data sheet specifies seven clocks of latency and 3.5--7 ns clock-to-data
  output delay. Board pin assignments and trace skew must be added before a
  generated `.sof` is considered hardware-safe.

## Reference clock

There are separate 27 MHz and 50 MHz top levels. Each uses one EP4CE6 PLL to
generate an exact 30 MHz ADC/DSP clock:

```text
27 MHz -- x10/9 --> 30 MHz
50 MHz --  x3/5 --> 30 MHz
```

The area profile uses a three-stage CIC `/625` followed by the original
23-tap half-band FIR `/2`, yielding exactly 24 ksps. The NCO word is
`round(778000 * 2^32 / 30000000) = 111382819`. The single-PLL clocking avoids
the fractional error and cascaded-PLL jitter of the first capacity experiment.

Use an active CMOS oscillator or external oscillator circuit, not a bare
crystal connected directly to the FPGA.

## Board wiring and proposed pin map

The supplied development-board schematic shows that the oscillator outputs are
single-ended: `CLK50M` is connected only to FPGA `PIN_24`, while `CLK27M` is
connected only to `PIN_90`. `PIN_25` and `PIN_91` are adjacent clock-capable
pins, not the second legs of those oscillator signals. The 50 MHz project uses
`PIN_24`. The active-low board reset button on `PIN_88` resets the complete
pipeline.

J4 is a convenient contiguous 3.3-V interface. The committed
`quartus/board_io.qsf` uses this wiring:

| J4 position | FPGA pin | Signal | External connection |
|---:|---:|---|---|
| 1..12 | 105, 106, 103, 104, 100, 101, 98, 99, 85, 86, 77, 83 | `adc_data[11:0]` | AD9226 D11 through D0, in that order |
| 13 | 76 | `adc_otr` | AD9226 OTR |
| J5-11 | 43 | `adc_clk_out` | AD9226 CLK, 30 MHz; dedicated PLL1 clock output |
| 15 | 30 | `s3_dclk` | ESP32-S3 GPIO13 |
| 16 | 31 | `s3_data` | ESP32-S3 GPIO14 |
| 17 | 32 | `s3_cs_n` | ESP32-S3 GPIO11 |
| 18 | 33 | `clock_locked` | ESP32-S3 GPIO9, active-high status |
| 19 | 34 | `s3_reset_n` | ESP32-S3 GPIO10, active-low/open-drain reset |
| 23, 24 | GND | common ground | AD9226 and ESP32-S3 ground |

This leaves the working PCM5102A bus untouched at S3 GPIO1=BCK, GPIO2=LRCK and
GPIO12=DIN. GPIO10 should be configured open-drain or driven low only; the FPGA
board already pulls reset high. It also keeps ADC D11..D0 sequential on J4 so
a ribbon cable or small adapter PCB does not need to cross the bus. Route all
12 ADC bits even though this 6K build currently computes with D11..D2. J4-14
(FPGA `PIN_28`) is spare. Set the adjustable `VIOB` bank rail to 3.3 V before
using the dedicated ADC-clock output on J5-11.

The on-board CH340 UART pins (`PIN_10`/`PIN_23`) remain free. The five
active-low LEDs provide direct hardware diagnostics:

| FPGA pin | LED vector | Meaning when illuminated |
|---:|---:|---|
| 1 | 4 | heartbeat; blinks at about 0.9 Hz when the 30 MHz sample clock is alive |
| 2 | 3 | ADC data changed during the latest 280 ms observation window |
| 3 | 2 | ADC healthy: recent data activity and no captured fault |
| 7 | 1 | fault: current/sticky OTR, DDC overrun, FFT overflow, or DFT1 format error |
| 11 | 0 | at least one complete DFT1 frame in the latest observation window |

Immediately after reset, allow one 280 ms window before interpreting ADC
activity/health. A static ADC bus turns the activity and healthy LEDs off;
an OTR or pipeline fault turns the red/fault LED on and the healthy LED off.
The DFT1 LED flickers with completed symbol frames. These indicators prove
clocking, digital sample transitions, range status, and FPGA pipeline flow;
they cannot by themselves prove RF signal quality or correct ADC bit ordering.
Verify that the board's I/O-bank rails are at 3.3 V before fitting the AD9226
or S3 cables, and join all three grounds.

## Quartus build

Quartus Prime Lite 20.1 is kept in a container:

```sh
docker pull --platform linux/amd64 raetro/quartus:20.1

make -C mcu-pilot/fpga-ad9226-cyclone4 fit-27
make -C mcu-pilot/fpga-ad9226-cyclone4 fit-50
make -C mcu-pilot/fpga-ad9226-cyclone4 report
make -C mcu-pilot/fpga-ad9226-cyclone4 verify
```

`verify` runs the Cyclone-specific M9K FIR-history implementation in Verilator
at the real 30 MHz/24 ksps rates. It checks pass-band gain and droop, FIR
stop-band rejection, the nearest 48-ksps CIC alias image, stream backpressure,
and over-range status behavior.

## EP4CE6 area profile

The 6K redesign makes four targeted trades:

1. FFT bins 42 through 246 stream directly into the DFT1 packet RAM instead
   of passing through a redundant 576-bin spectrum RAM.
2. The FIR delay line is a 32x32 M9K circular buffer rather than 736 fabric
   registers and a large tap mux.
3. The CIC is reduced from five 72-bit stages to three 54-bit stages. With the
   retained ten ADC bits, simulation measures -56.5 dB at the closest alias
   image while the following FIR measures -86.7 dB at its stop-band test.
4. Both oscillator options use one exact-ratio PLL and a `/1250` total
   decimation ratio.

The DFT1 wire format and the S3-side decoder contract are unchanged. The
three-stage CIC is the explicit 6K/cost profile; use the five-stage default in
larger devices when extreme adjacent-channel blocking is more important than
area.

The default ordering code is `EP4CE6E22C8N`; Quartus names its device database
entry `EP4CE6E22C8` (the lead-free `N` suffix is omitted). With the board pin
map applied, the 50 MHz build uses 5,468/6,272 LEs (87%), 117,024/276,480 RAM
bits (42%), 14/30 multiplier elements (47%), and one PLL. The final placed build
has +16.072 ns setup and +0.332 ns hold slack in the slow-85C model at the
internal 30 MHz clock. Always use the fresh post-pin-map report before hardware
testing; final production sign-off still needs measured PCB trace skew and
complete source-synchronous I/O timing.

## Program with a USB-Blaster

There are two different operations. `openFPGALoader` uses an uncompressed
`.rbf` for both:

- Loading the `.rbf` into FPGA SRAM takes effect immediately and is lost at power-off.
  Use this first for every pilot image.
- Writing the `.rbf` through the bundled EP4CE6E22 SPI-over-JTAG bridge programs
  the on-board U3 `EPCS4SI8N` configuration flash
  and survives power cycling. This is not the separate 8 MB user SPI flash.

Power the FPGA board normally, connect the keyed 10-pin USB-Blaster cable to
`JTAG1` with pin 1 aligned, and do not inject 5 V into the JTAG header. On this
macOS host, build in Docker but talk to USB with the native
`openFPGALoader`; Docker Desktop does not expose the raw USB-Blaster device.

Build a fresh, physically placed 50 MHz image and inspect the report:

```sh
docker pull --platform linux/amd64 raetro/quartus:20.1
make build-fpga-ad9226-ep4ce6-50
make report-fpga-ad9226-ep4ce6
make build-fpga-ad9226-ep4ce6-50-rbf
```

Install and detect the programmer on macOS:

```sh
brew install openfpgaloader
openFPGALoader --scan-usb
make detect-fpga-usb-blaster
```

The detection output must identify the EP4CE6 in the JTAG chain. If more than
one JTAG device is reported, pass the appropriate chain index through the raw
command instead of guessing. Some clone probes enumerate under another cable
ID; list the accepted names with `openFPGALoader --list-cables | rg -i blaster`
and override, for example,
`FPGA_USB_BLASTER_CABLE=usb-blaster_1 make detect-fpga-usb-blaster`.

For the recommended first, volatile test load:

```sh
make program-fpga-ad9226-ep4ce6-50-sram FPGA_PINMAP_APPROVED=YES
```

The exact underlying command is:

```sh
openFPGALoader -c usb-blaster -m -r \
  --fpga-part ep4ce622 \
  mcu-pilot/fpga-ad9226-cyclone4/build/50/ep4ce6_50.rbf
```

`FPGA_PINMAP_APPROVED=YES` is an intentional interlock: before supplying it,
compare `quartus/board_io.qsf` with the assembled wiring. A successful SRAM
load should make J4-18 (`clock_locked`) high and produce 30 MHz on J4-14. It
will revert to the old image after a power cycle.

Once the volatile test is good, write and verify the EPCS4 using the same
native macOS `openFPGALoader` installation:

```sh
make program-fpga-ad9226-ep4ce6-50-flash FPGA_PINMAP_APPROVED=YES
```

The exact underlying command is:

```sh
openFPGALoader -c usb-blaster --fpga-part ep4ce622 \
  -f --verify -r \
  mcu-pilot/fpga-ad9226-cyclone4/build/50/ep4ce6_50.rbf
```

The Homebrew openFPGALoader package includes
`spiOverJtag_ep4ce622.rbf.gz`; `--fpga-part ep4ce622` selects that bridge. The
bridge is loaded temporarily into FPGA SRAM, then writes the raw image to the
EPCS4 and verifies it.

As an optional Quartus-native recovery path, generate a JIC and program it from
Linux or Windows with Quartus Programmer (use `jtagconfig` to copy its exact
cable name):

```sh
make build-fpga-ad9226-ep4ce6-50-jic
jtagconfig
quartus_pgm -c "USB-Blaster [USB-0]" -m JTAG \
  -o "P;mcu-pilot/fpga-ad9226-cyclone4/build/50/ep4ce6_50.jic"
```

Power-cycle without the USB-Blaster and confirm `clock_locked` and the 30 MHz
ADC clock again. If the JTAG chain is absent, stop and check board power, cable
orientation, USB permissions/driver ownership, and whether another programmer
process has claimed the USB-Blaster.

The portable algorithm modules are read from the neighboring, verified FPGA
front-end tree. All Cyclone-specific top-level, clocking, project, constraint,
build and result files live only in this directory. The `CYCLONE_IV` macro
selects native carry chains, inferred M9K ROM/RAM, inferred DSP multipliers,
and the serialized FIR-history reader; the AGM implementation remains on its
existing code paths.
