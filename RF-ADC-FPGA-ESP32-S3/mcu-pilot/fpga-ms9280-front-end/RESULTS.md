# AGM Supra capacity results

Tool: AGM Supra 2026.01.b0 in `dhiru/supra:latest`

Image digest used for this run:
`sha256:16d40270bec5f5e432beacdd7d37551e23ad3eeb235cc59540694a00480b40d3`

## Integrated Mode-A production pilot

`ms9280_mode_a_fft_ag16k` is the deployable 30.72 MHz image. It joins the
ten-bit ADC capture, 778 kHz DDC and 24 ksps decimator to the Dream-matched
analytic projector, autonomous CP acquisition, continuous Q15 FFT and DFT1
SPI transport.

| Post-route result | AG16KL144A |
|---|---:|
| Logic cells | 11,213 / 16,624 (67.5%) |
| LUTs | 9,839 / 16,624 (59%) |
| Registers | 4,925 / 16,624 (29%) |
| M9K block RAMs | 26 / 56 (46%) |
| 18x18 multipliers | 9 / 56 (16%) |
| Pins | 16 / 251 (6%) |
| Post-route Fmax | 36.235 MHz |
| Worst setup slack at 30.72 MHz | +4.954 ns |
| Worst hold slack | +0.292 ns |
| Constraint coverage | 99.0% |

The 261,657-byte passive-serial RBF has SHA-256
`6df49e88db8b1ec3db41131358f06ed1c8477be47a474f0186f3932f522c60ef`.
The S3 build embeds and reports both values at boot. Supra completed with zero
fatal errors, errors or warnings. The final critical path is the external ADC
data input to its first register; the provisional 23--27 ns input window must
still be confirmed at the populated FPGA pins before production signoff.

The integrated ESP32-S3 application is 2,162,448 bytes and the complete merged
flash image is 2,227,984 bytes. Its embedded RBF is byte-for-byte identical to
the timing-closed source artifact. The current build hashes are:

| Artifact | SHA-256 |
|---|---|
| `dream_split_ofdm_s3.bin` | `d69e977c53bfc3a55fab3f77ea38e08a5fdcec9c2146677c4cdd539a79ef3d0b` |
| `merged-flash.bin` | `3f39ce2399f2b4f02964fcc6182c6a14c0f05834245d89954f829ac352aae0df` |

The executable correctness gate emits 444 post-warmup symbols from the saved
IQ recording. Both those RTL carriers and Dream's aligned oracle decode to
768,000 PCM samples with exact FNV-1a hash `9c098605f237a5cb`. The DFT1 link
gate separately verifies the 838-byte, 205-carrier transaction and CRC failure
handling.

Reproduce the complete integration with:

```sh
make verilator-fpga-mode-a-fft-pcm
make verilator-fpga-mode-a-fft-spi
make build-split-ofdm-s3-agm-boot
```

## Production 10-bit DDC checkpoint

The separate `ms9280_ddc_ag16k` top level implements the actual ten-bit
MS9280 capture, 778 kHz NCO/mixer, five-stage CIC /640, 23-tap half-band /2,
and CRC-protected FPGA-master SPI transport. Unlike the capacity probe below,
these figures are from the production-pin wrapper and the executable DSP RTL.

| Post-route result | AG10KL144 | AG16KL144A |
|---|---:|---:|
| Logic cells | 6,051 / 10,960 (55%) | 6,070 / 16,624 (36%) |
| LUTs | 5,054 / 10,960 (46%) | 5,054 / 16,624 (30%) |
| Registers | 2,750 / 10,960 (25%) | 2,750 / 16,624 (16%) |
| M9K block RAMs | 4 / 46 (8%) | 4 / 56 (7%) |
| 18x18 multipliers | 3 / 23 (13%) | 3 / 56 (5%) |
| Pins | 16 / 187 (8%) | 16 / 251 (6%) |
| Post-route Fmax | 37.511 MHz | 38.546 MHz |
| Worst setup slack at 30.72 MHz | +5.893 ns | +6.609 ns |
| Worst hold slack | +0.660 ns | +0.550 ns |
| Constraint coverage | 98.4% | 98.4% |

Both native builds completed with zero fatals, errors, or warnings and emitted
SRAM programming files. The AG10K result establishes that the complete ADC-to-
SPI DDC fits the smaller device with 46% logic-cell, 92% BRAM, and 87%
multiplier capacity still free.

The final passive-serial images are 148,601 bytes for AG10K and 237,455 bytes
for AG16K. The AG16K image embedded by the verified ESP32-S3 boot build has
SHA-256 `3700660d58f404105bd1c0e03cd240c5d22c376e781075ed12fcd1e7596f22e1`;
the generated firmware records and prints this hash and the byte count.

The behavioral gates measured 960 output samples with the programmed tune word
resolving to 778000.001907 Hz. A 5 kHz edge tone is -0.747 dB relative to a
1 kHz tone, a 20 kHz alias is rejected by 87.349 dB, and the measured all-bin
SFDR is 96.575 dB. Backpressure, ten injected OTR samples, sticky status, and
the 80-bit SPI sequence/flag/I/Q/CRC format all pass. These numbers validate
the digital implementation; they do not replace analog RF measurements.

Supra's native router cannot reliably route ordinary inferred carry chains
across 16-bit tile boundaries. The checked-in implementation consequently
uses explicit small carry-select chunks for the 72-bit CIC and other wide
arithmetic. This is a functional vendor-tool workaround, not reduced numerical
precision: the CIC still retains the mathematically required 72-bit state.

The current input-delay constraint uses the MS9280 datasheet's 25 ns *typical*
clock-to-data value with a provisional 23--27 ns window. ADC data and OTR are
registered immediately at the input boundary; the critical path now terminates
at an ADC data input register. Measure clock/data timing at the populated FPGA
pins and replace this estimate before hardware or PCB production signoff.

Reproduce this checkpoint with:

```sh
make verilator-ms9280-ddc
make build-fpga-ddc-production-ag10k
make build-fpga-ddc-production-ag16k
```

Input clock constraint: 30.720 MHz. The saved RTL uses this clock for the
MS9280 and decimates by 128 and then by 10 to produce 24 ksps complex IQ.

| Post-route result | AG10KL144 | AG16KL144A |
|---|---:|---:|
| Logic cells | 2,913 / 10,960 (26%) | 2,905 / 16,624 (17%) |
| LUTs | 2,095 / 10,960 (19%) | 2,095 / 16,624 (12%) |
| Registers | 2,335 / 10,960 (21%) | 2,335 / 16,624 (14%) |
| M9K block RAMs | 32 / 46 (69%) | 32 / 56 (57%) |
| 18x18 multipliers | 10 / 23 (43%) | 10 / 56 (17%) |
| PLLs | 0 / 2 | 0 / 4 |
| Pins | 17 / 187 (9%) | 17 / 251 (6%) |
| Post-route Fmax | 54.289 MHz | 56.424 MHz |
| Worst setup slack | +14.132 ns | +14.829 ns |
| Worst hold slack | +0.036 ns | +0.326 ns |

Both builds generated SRAM programming files and completed with zero errors.
Supra emitted one warning in each build: timing-constraint coverage was 81.9%
for AG10K and 81.6% for AG16K. The single functional clock is constrained;
asynchronous reset and the small external streaming control interface account
for much of the uncovered set. Production constraints must cover the final SPI
interface and input/output delays before PCB sign-off.

## Interpretation

The 10K device has ample logic and multiplier headroom. Block RAM is the
tightest resource: 14 M9Ks remain, about 126 Kbit including parity. The probe
deliberately reserves two FFT banks, cyclic-prefix history, channel history and
a deep output FIFO. A production implementation should reuse the FFT banks and
right-size the FIFO instead of consuming that remaining margin casually.

This result confirms **capacity and timing for the serialized architecture
probe**, not receiver correctness. The probe's FFT/pilot/channel block is a
shared complex arithmetic and memory envelope; it is not yet the bit-exact
Dream algorithm. Selection of AG10KL144 for production remains conditional on
replaying the known-good 778 kHz IQ capture through complete RTL and matching
the qualified equalized-cell stream and downstream ESP32-S3 PCM result.

## Reproduce

```sh
docker pull --platform linux/amd64 dhiru/supra
make build-fpga-frontend
make report-fpga-frontend
```

The builds are deliberately serialized because concurrent Supra native
place-and-route processes proved unreliable in this container.

## Real Mode-A FFT checkpoint

The separate bit-accurate Q15 FFT is materially smaller than the architectural
capacity probe. Its production-style two-symbol ping-pong wrapper physically
fits AG10KL144 at 2,093 logic cells, 9 M9Ks and one multiplier, with 67.645 MHz
post-route Fmax against 30.72 MHz. The bare core uses 1,873 logic cells and four
M9Ks. All 666 synchronized Mode-A frames in the saved 778 kHz recording match
Dream's useful FFT carriers within one LSB. See `VERILATOR_RESULTS.md` for the
full numerical and cadence evidence.

## Robust post-FFT checkpoints

The programmable Wiener frequency FIR and fixed-point complex equalizer pass
600-frame Verilator oracle runs, and the resulting equalized capture decodes to
the same 844,800-sample PCM hash as floating-point Dream. Their independent
AG10K post-route fits are:

| Block | Logic | M9K | MULT | Fmax |
|---|---:|---:|---:|---:|
| Wiener FIR, Q2.14 coefficients/Q10.7 channel | 886 | 17 | 1 | 72.270 MHz |
| Q8.8 complex equalizer/channel magnitude | 1,385 | 0 | 1 | 84.034 MHz |

The ping-pong FFT plus these two independently fitted blocks total 4,364 logic
cells, 26 M9Ks and three multipliers as a conservative pre-integration estimate.
The complete top-level fit, final constraints and impaired-channel suite remain
mandatory. Linear channel interpolation is not a production substitute: the
Dream performance study documents a substantial non-pilot-carrier loss in
multipath conditions.
