# Pico Dev-iCE DDC review

Upstream: `https://github.com/frohro/pico-dev-ice`

Reviewed branch/commit: `2026` at `75d96c4`, plus the uncommitted HardwareRX
schematic update inspected on 2026-09-04. The latter changes the ADC symbol and
routing, so its exported KiCad schematic netlist—not the still-stale PCB file—
is the pin-map authority for the production DDC wrapper.

## What is available

The repository has a working iCE40UP5K DDC bitstream, board constraints, Pico
firmware, mathematical design notes, and a verification-first laboratory plan.
The active FPGA handoff explicitly contains no HDL implementation: its README
says the pin map is provided while the HDL team chooses the module structure.
No Verilog source was therefore copied into this project.

## Proven ideas adopted here

- The updated HardwareRX design exposes the MS9280's complete **10-bit
  offset-binary** interface. Conversion is exactly
  `{~adc_data[9], adc_data[8:0]}`; dropping D8/D9 would throw away 12 dB of
  quantizer range and is no longer acceptable.
- Keep the entire DSP chain in the 30.72 MHz domain and use clock enables at
  decimated rates. Do not manufacture slow clocks inside the datapath.
- Make signedness and every bit-growth boundary explicit at mixers and CIC
  accumulators.
- CIC integrators intentionally use fixed-width two's-complement wraparound;
  saturation inside the integrator chain is incorrect.
- The working receiver uses a 32-bit phase accumulator, quadrature lookup,
  separate I/Q mixer and CIC paths, and a short compensation FIR.
- Use independent software golden models, impulse/step/tone/full-scale tests,
  valid-only output checking, and injected-bug tests before hardware.
- Hold serialized output stable under backpressure. The new Verilator test
  exercises this and already caught a FIFO-per-bit advancement bug in our
  original capacity probe.

## Deliberate differences for DRM

Pico Dev-iCE emits general-purpose 48/96 ksps I/Q. This project needs a narrow
DRM channel at 24 ksps and then performs acquisition, a 576-point Mode-A FFT,
pilot processing and channel equalization. We therefore cannot transplant its
3-stage `R=640/320` CIC parameters directly. The production choice will be
either a 48 ksps proven-style CIC plus a sharply controlled decimate-by-two FIR,
or the existing staged `R=128` CIC plus FIR `/10`, selected by recorded-vector
alias rejection and final AGM utilization.

The Pico design's five-tap droop compensator is useful precedent but is not a
substitute for the DRM channel-select filter. Our 24 ksps path must preserve the
approximately 10 kHz occupied DRM channel while preventing aliases across the
12 kHz output Nyquist boundary.

## Updated HardwareRX production pin contract

The updated schematic exports the following source-synchronous connection.
Route all ten data bits together with `OTR` and the return clock; keep their
length/skew controlled and preserve the shown bit ordering.

| MS9280 signal/pin | AGM AG16KL144A pin |
|---|---:|
| D0 / 3 | 128 |
| D1 / 4 | 132 |
| D2 / 5 | 129 |
| D3 / 6 | 133 |
| D4 / 7 | 135 |
| D5 / 8 | 137 |
| D6 / 9 | 138 |
| D7 / 10 | 141 |
| D8 / 11 | 142 |
| D9 / 12 | 143 |
| OTR / 13 | 144 |
| CLK / 15 | 44 through R29 |

The board's 30.72 MHz oscillator reaches FPGA pin 23 through R48. The initial
FPGA-to-S3 transport assignment is DCLK pin 12 to S3 GPIO41, DATA0 pin 13 to
GPIO42, and active-low frame select pin 39 (`RX_DATA`) to GPIO9. Configuration
control is nCONFIG to S3 GPIO38, nSTATUS to GPIO39 and CONF_DONE to GPIO40.
These are captured in `ms9280_ddc_ag16k.vex`; check them again after PCB
annotation.

The same schematic export straps FPGA MSEL2=1, MSEL1=0 and MSEL0=1. That is
active-serial mode, whereas the S3 boot loader uses passive serial and requires
`MSEL[2:0]=000`. Ground MSEL2 and MSEL0 on the next schematic/PCB revision;
firmware cannot repair a configuration mode sampled during FPGA power-on.

MS9280 v1.3 gives 25 ns as a *typical* clock-to-data delay but does not give a
guaranteed min/max window. The checked-in SDC therefore uses provisional
23–27 ns delays. Scope data/clock at the FPGA pins and replace those estimates
before production sign-off.
