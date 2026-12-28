# AGM FPGA frontend for MS9280 DRM reception

This project contains both the original capacity experiments and the integrated
AG16KL144A production pilot. The latter captures a ten-bit MS9280 at 30.72
MS/s, tunes and decimates the 778 kHz service to 24 ksps, performs
Dream-compatible analytic projection, Mode-A CP acquisition and a normalized
576-point Q15 FFT, then sends 205 carriers per symbol to the ESP32-S3 as a
CRC-protected `DFT1` SPI transaction.

The complete saved-IQ-to-PCM gate is:

```sh
make verilator-fpga-mode-a-fft-pcm
```

It processes 360,000 recorded IQ samples in Verilog, emits 444 post-warmup
symbols, and the MCU decoder produces 768,000 PCM samples with the exact Dream
reference hash `9c098605f237a5cb`. The independent SPI test validates the
838-byte physical frame and corruption rejection:

```sh
make verilator-fpga-mode-a-fft-spi
```

Build the deployable AG16K image with:

```sh
make build-fpga-mode-a-fft-production-ag16k
```

### 48 MHz clock option

A 48 MHz MS9280 clock is feasible but is not a drop-in oscillator change for
this image. It requires a `/1000` CIC followed by the existing `/2` half-band
stage to retain 24 ksps, a 48 MHz-specific NCO phase word, and a transport
divider of six for an 8 MHz S3 SPI clock. The post-decimation Mode-A logic is
otherwise unchanged. The present production checkpoint uses 30.72 MHz and a
total `/1280` decimation; its DDC has not closed a 48 MHz timing constraint.
The complete production image currently closes at 36.235 MHz post-route, so
the existing RBF must never be clocked at 48 MHz. A 48 MHz variant should target
at least 55--60 MHz post-route margin after retiming/pipelining the ADC-facing
DDC path.
Keep the board able to populate either oscillator, but do not populate 48 MHz
until a separate `48m` build passes DDC response, exact PCM, physical fit and
post-route timing gates.

The older probe includes the resource classes and storage envelope for 8-bit
offset-binary MS9280 ADC capture, DDC, 30.72 MS/s to 24 ksps decimation,
cyclic-prefix synchronization, a
serialized 576-point FFT/pilot/channel complex engine, channel history, and an
output FIFO. It intentionally shares arithmetic because one DRM Mode-A symbol
provides 819,200 clocks at 30.72 MHz. It is not the deployable receiver image;
use the production target above.

The DDC is fixed to 778 kHz (`PHASE_STEP=108772284`) for this experiment. The
pin file is a package-capacity assignment only; it is not a production MS9280
board pinout.

The directory now also contains a separate real fixed-point implementation,
`drm_fft576_q15.sv`. It is a normalized 576-point Mode-A FFT, not part of the
older capacity-probe datapath. Executable RTL validation and the staged Dream-
equivalence plan are documented in [`VERILATOR.md`](VERILATOR.md), with
measured runs in [`VERILATOR_RESULTS.md`](VERILATOR_RESULTS.md). The capacity
probe passes only the clock/reset/cadence smoke gate. The real FFT passes
synthetic and recorded-station numerical gates. A separate programmable Wiener
frequency FIR and fixed-point equalizer now pass their oracle, physical-fit and
decoded-PCM gates. They are now joined to an FPGA-master `DEQ1` SPI transport,
whose bit-level output reaches the emulated MCU decoder with exact PCM parity.
Time interpolation, pilot tracking and adaptive coefficient control still
require production top-level integration.
The network-free Verilator-to-emulated-P4 PCM checksum test is documented in
[`E2E_EMULATION.md`](E2E_EMULATION.md).

Today's strict chained acceptance command is:

```sh
make fpga-p4-pcm-hash
```

It runs the serialized Q10.7 Wiener RTL output through the Q8.8 equalizer RTL,
samples the actual 7.68 MHz SPI-mode-0 `DEQ1` bitstream, validates CRC, and runs
the reconstructed cells through the emulated P4 DRM/FDK stack, then
requires the exact 844,800-sample PCM hash `3c9faeef3836766f`.

The related Pico Dev-iCE SDR was reviewed for proven frontend structure. The
findings and the ideas adopted from Prof. Rob Frohne's design notes are saved
in [`PICO_DEV_ICE_REVIEW.md`](PICO_DEV_ICE_REVIEW.md). Its repository contains
a working FPGA bitstream but no HDL source, so no Verilog was copied.

## Production 10-bit ADC-to-S3 DDC checkpoint

`ms9280_ddc_24k.sv` is separate from the older capacity envelope. It captures
all ten offset-binary MS9280 bits at 30.72 MS/s, tunes with a programmable
32-bit NCO and a 12-bit-phase quarter-wave DDS, mixes into complex I/Q using AGM hard
multipliers, decimates by 640 with a five-stage CIC, and applies a 23-tap
half-band channel filter with decimation by two. The output is signed Q15
complex I/Q at 24 ksps.

The DDS uses four M9Ks for simultaneous sine/cosine reads and has a theoretical
phase-truncation floor near -72 dBc, below the ideal quantization-noise floor of
the 10-bit ADC. Its table is reproducible with:

```sh
cd mcu-pilot/fpga-ms9280-front-end
ruby tools/generate_dds_q15_rom.rb drm_dds_q15_1024.svh
```

`ddc_iq_spi_tx.sv` transports each sample as an 80-bit, SPI-mode-0 frame:

```text
sync 0xd24c | sequence | flags | I16 | Q16 | CRC16/CCITT-FALSE
```

At the 30.72 MHz board clock the 7.68 MHz link occupies about 10.42 us of each
41.67 us sample period. Sequence numbers, CRC, sticky ADC-overrange and output-
overrun flags make link failures observable by the S3.

Run the standalone DSP and wire-format gates:

```sh
make verilator-ms9280-ddc
```

Fit either pin-compatible target using the updated HardwareRX schematic pin
contract:

```sh
make build-fpga-ddc-production-ag10k
make build-fpga-ddc-production-ag16k
```

Both production DDC wrappers close the 30.72 MHz constraint in native Supra.
The measured AG10KL144 fit is 6,051 logic cells, four M9Ks and three hard
multipliers at 37.511 MHz post-route Fmax; AG16KL144A is 6,070 logic cells,
four M9Ks and three multipliers at 38.546 MHz. The detailed resource, timing,
filter-response and transport results are in [`RESULTS.md`](RESULTS.md).

This checkpoint ends at CRC-framed 24 ksps complex IQ. It does not yet claim
that the FFT, pilot/channel estimator, equalizer and S3 decoder have been
integrated into this same physical top level. Keep those downstream PCM-hash
gates separate until that integration is complete.

The exact ADC, clock and S3 mappings and the remaining board-level timing
qualification are documented in
[`PICO_DEV_ICE_REVIEW.md`](PICO_DEV_ICE_REVIEW.md#updated-hardwarerx-production-pin-contract).
Do not release a PCB from the older `.kicad_pcb`: at the time of this review it
had not yet been updated to match the new ten-bit schematic.

Build both pin-compatible LQFP-144 candidates using AGM Supra 2026.01.b0:

```sh
docker pull --platform linux/amd64 dhiru/supra
make -C mcu-pilot/fpga-ms9280-front-end
make -C mcu-pilot/fpga-ms9280-front-end report
```

The same commands are exposed at the repository root:

```sh
make build-fpga-frontend
make build-fpga-frontend-ag10k
make build-fpga-frontend-ag16k
make report-fpga-frontend
```

Build one target:

```sh
make -C mcu-pilot/fpga-ms9280-front-end ag10k
make -C mcu-pilot/fpga-ms9280-front-end ag16k
```

Run and physically fit the real Q15 FFT independently:

```sh
make verilator-fpga-fft
make verilator-fpga-fft-golden
make verilator-fpga-fft-replay
make verilator-fpga-fft-pingpong
make build-fpga-fft-ag10k
make build-fpga-fft-ag16k
make build-fpga-fft-pingpong-ag10k
make verilator-fpga-wiener-golden
make verilator-fpga-channel-wiener
make build-fpga-channel-wiener-ag10k
make verilator-fpga-equalizer-pcm
make build-fpga-equalizer-ag10k
make verilator-fpga-equalized-link
make build-fpga-equalized-link-ag16k
make fpga-p4-pcm-hash
```

The golden command builds a separate fixed-OFDM Dream executable, captures
the synchronized 576-sample FFT input and output carriers from the checked-in
778 kHz recording, and leaves the ordinary live host executable undisturbed.

The ping-pong simulation and fit targets validate the actual continuous-input
wrapper: two M9K-backed symbol banks accept 24 ksps input while the serialized
FFT drains the preceding frame. The measured AG10K fit uses 2,093 logic cells,
9 M9Ks and one multiplier, and closes at 67.645 MHz for a 30.72 MHz constraint.

## Channel-estimation quality is a product requirement

Dream's published [channel-estimation performance study](https://drm.sourceforge.io/performance.html)
is an explicit constraint on this port. In its mode-B/channel-3/20 dB test,
linear frequency interpolation loses roughly 7 dB on carriers without pilots.
DFT interpolation removes most of that penalty but has edge limitations; the
Wiener method is about 1 dB better and remains uniform between pilot and
non-pilot carriers. Consequently:

- linear interpolation is a regression baseline and emergency build option,
  not the production default;
- the FPGA data plane implements Dream's programmable Wiener FIR coefficients;
- fixed-point changes must pass saved impaired-channel vectors and the decoded
  PCM gate, not merely a clean strong-signal recording;
- adaptive Wiener coefficient calculation can run on the ESP32-S3 control
  plane at its slow update cadence while the per-symbol FIR runs in FPGA.

The current saved 778 kHz capture proves arithmetic equivalence and PCM parity.
It is not, by itself, the fading/multipath qualification suite; synthetic and
off-air impairment fixtures remain a production gate.

Do not run the two Supra place-and-route jobs concurrently. The local Makefile
enforces serial builds even when an outer invocation uses `-j`.

The production decision requires three gates beyond fitting this probe:

1. fixed-point stage comparison with the checked-in 778 kHz IQ recording;
2. timing closure with the final pinout and board clock;
3. live equalized-cell output that reproduces the qualified ESP32-S3 PCM hash.

AG16KL144A and AG10KL144 are pin-compatible, so a board designed to the common
pinout can retain AG16K as a low-risk population option.

## Capacity result

Both targets completed native mapping, placement, routing, timing analysis and
bitstream generation with Supra 2026.01.b0. The checked-in summary is in
[`RESULTS.md`](RESULTS.md); full generated logs remain under `build/ag10k` and
`build/ag16k` and can be reproduced by the commands above.

The generated AG16K `ms9280_frontend_probe_slave.rbf` can be embedded and
passive-serial loaded by the ESP32-S3 boot-stage pilot. See
[`../split-ofdm-s3/README.md`](../split-ofdm-s3/README.md#configure-an-ag16kl144a-from-the-s3-at-boot).
Successful configuration proves the loader and bitstream integrity only; it
does not promote this capacity probe to a complete receiver frontend.

The capacity-envelope AG10KL144 result is 2,913/10,960 logic cells, 32/46 M9K
blocks, 10/23 multipliers, and 54.289 MHz post-route Fmax for a 30.72 MHz
constraint. This confirms that the serialized architectural envelope fits the
10K part. It does not yet prove bit-exact DRM decoding; the three production
gates above remain mandatory. The real FFT's separate fit and timing results
are recorded in `VERILATOR_RESULTS.md`; do not add its utilization to the
capacity probe because the probe's fake FFT resources are placeholders for it.
