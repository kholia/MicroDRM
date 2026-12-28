# Verilator validation plan

Verilator is the primary executable-RTL gate for this frontend. It is fast,
cycle accurate for synthesizable logic, supports assertions and waveform
tracing, and uses the same Verilog that AGM Supra synthesizes. Icarus Verilog
is useful as a second parser, but is much slower for a full recording. Formal
checks should later complement Verilator for FIFOs, address bounds and
ready/valid invariants; they do not replace the recorded-signal regression.

The checked-in recording creates two distinct test boundaries:

```text
synthetic 8-bit offset-binary MS9280 ADC at 30.72 MS/s
  -> raw MS9280 RTL smoke test

spyserver_778k_24k.cs8, complex IQ at 24 ksps
  -> acquisition/time sync -> 576-point FFT -> pilot sync
  -> channel estimation/equalization -> framed cells
  -> compare with Dream oracle -> existing ESP32-S3 downstream decoder
```

The Airspy recording cannot validate the raw MS9280 pins directly: it is
already complex IQ produced by another radio. A simulation-only complex-IQ
injection port at the post-decimator boundary is therefore required for the
algorithmic test. The production ADC/DDC/decimator is validated independently
with synthetic vectors and eventually with captured MS9280 samples.

## Commands

Run the current synthesizable capacity design through lint, compilation and a
100 ms clock-level smoke test:

```sh
make verilator-fpga-smoke
make verilator-fpga-iq-replay
```

The second command replays every complex sample of the checked-in 15-second
CS8 recording through the synthesizable IQ ingress under input and output
backpressure. It checks ordering, signed 8-to-16 conversion, stall stability
and a complete-stream hash.

Build and open the optional real-time SDL2/OpenGL spectrum display:

```sh
make verilator-fpga-spectrum
```

The viewer reads samples only after they cross the Verilated ready/valid IQ
module. It displays a 2,048-bin Hann-windowed FFT over the 24 ksps complex
recording, with a -12 to +12 kHz span. Space pauses, `R` restarts, Up/Down
change the dB range, and Escape or `Q` exits. SDL2 and the platform OpenGL
development library are optional dependencies; headless tests do not link them.
For an automated window/context smoke test, invoke the generated executable
with a second auto-close duration argument, for example `1.0` seconds.

Generate CRC-checked post-FFT and post-equalizer references from Dream's
working 778 kHz recording:

```sh
make build-split-ofdm-host
make verilator-fpga-golden
```

The real serialized 576-point Q15 FFT has its own synthetic and recorded-
station gates:

```sh
make verilator-fpga-fft
make verilator-fpga-fft-golden
make verilator-fpga-fft-replay
make verilator-fpga-fft-pingpong
```

The golden target builds `split-ofdm-s3/build/host-fixed-ofdm/dream` and saves
both the synchronized pre-FFT samples and the fixed-point Dream output. The
replay target checks useful carriers from 64 Mode-A symbols by default; set
`FFT_CAPTURE_FRAMES` on the nested FPGA Make invocation to raise the limit.
The ping-pong target sends three full frames at the real 24 ksps cadence,
injects output stalls, and requires zero input stalls and scalar-FFT agreement.

Run the complete recorded Mode-A set and physically fit the buffered design:

```sh
FFT_CAPTURE_FRAMES=666 make verilator-fpga-fft-replay
make build-fpga-fft-pingpong-ag10k
```

Exercise the integrated history/Wiener/equalizer data plane and its physical
FPGA-master SPI link:

```sh
make verilator-fpga-equalized-pipeline
make verilator-fpga-equalized-spi
make verilator-fpga-equalized-link-pcm
make build-fpga-equalized-link-ag16k
```

The link test does not shortcut through a transaction-level adapter. It samples
SPI mode-0 clock/data edges, reconstructs every `DEQ1` byte, validates the
CRC-16, and only then converts Q8.8 cells to the existing MCU input capture.

Inspect any reference or candidate capture:

```sh
python3 mcu-pilot/fpga-ms9280-front-end/tools/compare_ofdm.py \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/reference/ofdm.frames

python3 mcu-pilot/fpga-ms9280-front-end/tools/compare_equalized.py \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/reference/equalized.frames
```

Compare the eventual Verilator result with absolute and relative tolerances:

```sh
python3 mcu-pilot/fpga-ms9280-front-end/tools/compare_ofdm.py \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/reference/ofdm.frames \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/candidate/ofdm.frames \
  --tolerance 2

python3 mcu-pilot/fpga-ms9280-front-end/tools/compare_equalized.py \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/reference/equalized.frames \
  mcu-pilot/fpga-ms9280-front-end/build/verilator/candidate/equalized.frames \
  --absolute 0.001 --relative 0.001
```

Generated input, oracle frames, logs, simulator objects and programming files
remain below `build/` and are intentionally not committed.

## Numerical contract

The synthesizable DRM core will accept signed complex 16-bit IQ plus
`iq_valid/iq_ready` at 24 ksps. Output cells use ready/valid framing and carry
mode, occupancy, symbol ID, complex equalized value, channel reliability and a
shared block exponent. The C++ Verilator adapter converts that fixed-point
stream to the existing network-order `DOFM` format, allowing the same capture
parser and ESP32-S3 decoder to consume host and RTL results.

Floating-point equality is not the final correctness criterion for a fixed-
point port. Gates progress in this order:

1. reset, cadence, backpressure, memory bounds and deterministic output;
2. acquisition mode and symbol boundaries;
3. FFT bins versus stage vectors, including scale/exponent;
4. pilot decisions and channel estimates within declared error bounds;
5. FAC/SDC/MSC bits and xHE access units identical downstream;
6. the established PCM sample count and hash reproduced by the S3 stack.

The present `ms9280_frontend_probe.v` passes only gate 1. Its serialized
FFT/pilot/channel engine is a fitted resource envelope, not an implementation
of Dream. The separate `drm_fft576_q15.sv` now passes gate 3 for Mode A within
one Q15 LSB on synthetic vectors and the saved station. Acquisition, pilot and
channel blocks must still replace the remaining placeholders one stage at a
time; an FFT pass alone is not a complete DRM frontend. The separate joined
Wiener/equalizer/DEQ1 link passes gates 4--6 when supplied with Dream-captured
time pilots, adaptive coefficients and delayed carriers. Acquisition, pilot
extraction/time interpolation and coefficient generation remain the explicit
host-assisted inputs.

## End-to-end emulated decoder

The network-free P4 firmware gate embeds the Verilated candidate frames and
runs the remaining DRM/xHE-AAC stack under `esp-emu`:

```sh
make fpga-p4-pcm-hash
```

See [E2E_EMULATION.md](E2E_EMULATION.md) for the exact emulated boundary, PCM
hash contract, commands, and the explicit limitation that acquisition,
FFT-to-pilot extraction, and adaptive-coefficient preparation are still
host-assisted today. The Wiener FIR and equalizer in this gate are RTL output,
not copied floating-point oracle cells.
