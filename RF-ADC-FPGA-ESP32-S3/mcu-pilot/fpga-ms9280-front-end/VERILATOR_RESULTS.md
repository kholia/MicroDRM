# Verilator results

Tool: Verilator 5.050 on macOS arm64

## Clock-level MS9280 smoke test

Command:

```sh
make verilator-fpga-smoke
```

Result after correcting the interface to the MS9280's 8-bit offset-binary bus:

```text
cycles=3072000
wall=0.220 s
simulation rate=13.9 million ADC clocks/s
24 ksps outputs=2399 (nominal 2400, one-sample startup latency)
accepted serial bits=73728 (2304 complete words)
backpressure hold violations=0
stream hash=0e74826ff4d533fa
verdict=PASS
```

Verilator lint completes without warnings. Its behavioral `alta_mult` model
matches the AGM primitive's 18x18/dual-9x9 port packing and sign controls used
by this design.

The initial simulation caught a genuine RTL bug: the one-bit output advanced
the FIFO on every accepted bit. The repaired serializer holds each word for 32
accepted clocks, advances only after its final bit, and remains stable whenever
`stream_ready` is low.

## Complete prerecorded-IQ ingress replay

Command:

```sh
make verilator-fpga-iq-replay
```

Result:

```text
input bytes=720000
complex samples=360000 (15.0 seconds at 24 ksps)
accepted outputs=360000
input hash=6d4bf909333e9af7
output hash=6d4bf909333e9af7
sample mismatches=0
backpressure hold violations=0
verdict=PASS
```

This is the first synthesizable block on the recorded-IQ path. It establishes
the ready/valid and signed CS8-to-S16 contract but does not yet perform DRM
acquisition or OFDM.

## Dream oracle vectors

Command:

```sh
make verilator-fpga-golden
```

The generator runs the established Dream host receiver twice against the same
recording and retains CRC-protected vectors under `build/verilator/reference`:

| Boundary | Frames | Values | SHA-256 |
|---|---:|---:|---|
| post-FFT Q15 OFDM | 729 | 150,949 complex carriers | `3f52cdef4b22fd146c6154852a98e1274e027b98339ef9dd9651e982d1547793` |
| F32 channel-equalized | 664 | 136,968 cells | `a9249fa81bacbc7419bb257a628b9b3c5471c0bbc3d389f6db2a0b553e8ed84c` |

Both streams contain contiguous sequences, valid header/payload CRCs, a 24 kHz
sample rate, and finite values. The differing frame counts are expected: the
post-FFT tap sees acquisition/transient symbols that do not all reach the
channel-equalized boundary.

## Interactive spectrum

The SDL2/OpenGL executable builds successfully with SDL 2.32.70 and the macOS
OpenGL framework:

```sh
make verilator-fpga-spectrum
```

It performs a 2,048-point Hann-windowed display FFT on samples that have crossed
the Verilated IQ ingress. This FFT is diagnostic UI code, not part of the FPGA
or the numerical DRM acceptance path.

## Autonomous Mode-A frontend and PCM parity

Commands:

```sh
make verilator-fpga-mode-a-cp
make verilator-fpga-mode-a-fft
make verilator-fpga-mode-a-fft-spi
make verilator-fpga-mode-a-fft-pcm
```

The integrated path uses the production arithmetic boundary: Dream's 101-tap
analytic-signal projection in serialized Q17, cyclic-prefix Mode-A acquisition,
the continuous Q15 FFT and the 205-carrier DFT1 transport. The capture gate
feeds 360,000 signed-16 complex samples and suppresses 108 startup symbols:

```text
verilator-mode-a-fft-capture samples=360000 lock-sample=6500 frames=444
warmup=108 malformed=0 end-phase=41 overflow=0 verdict=PASS
```

Those independently generated Verilog carriers and the aligned Dream oracle
each traverse the same portable MCU demap/FEC/FDK-xHE stack:

```text
qualification mode=ofdm-wire calls=444 wire_frames=444 pcm=768000
nonzero=681956 peak=1265 pcm_rate=48000 channels=2
hash=9c098605f237a5cb sink_errors=0
PASS: Dream and autonomous Q15 FPGA frontends converge on PCM
```

The physical link gate emits exactly 838 bytes for 205 carriers and rejects a
deliberately corrupted CRC. The header's time correction is zero because this
field represents an incremental sample slip; the fixed CP-safe FFT-window
advance is local to the FPGA and must not be accumulated by Dream.

## Real 576-point Q15 FFT

Commands:

```sh
make verilator-fpga-fft
make verilator-fpga-fft-golden
make verilator-fpga-fft-replay
```

The synthesizable core factors the transform into nine serialized 64-point
radix-2 FFTs and a nine-point outer DFT. It uses one explicit AGM 18x18 hard
multiplier and one initialized M9K quadrant table. Every radix stage divides
by two and the outer DFT divides by nine, matching Dream's `FFT/576` Q15
contract.

Synthetic impulse, bin-centered complex tone and pseudorandom vectors all
pass. The recorded-station replay also passes:

```text
verilator-fft576-capture frames=666 skipped=56 components=275844
cycles=74805120 worst-lsb=1 mismatches=0 tolerance=4 verdict=PASS
```

The first 56 captured symbols are receiver acquisition probes in Mode B and
are intentionally skipped by this Mode-A core. The following vectors cover
Mode A occupancies 3 and 2. A no-stall frame takes 112,320 controller clocks,
about 3.656 ms at 30.72 MHz, versus a 26.67 ms Mode-A symbol. This is 7.29x
faster than the symbol cadence, but not short enough to run only inside the
2.67 ms guard interval.

The production-style `drm_fft576_pingpong` wrapper was therefore tested with
three different random symbols arriving at exactly one sample per 1,280
fabric clocks (24 ksps). Periodic output backpressure was injected:

```text
verilator-fft576-pingpong frames=3 sent=1728 received=1728 done=3
cycles=2324128 input-stalls=0 max-bank-mask=0x2 worst-lsb=1
mismatches=0 verdict=PASS
```

Both the bare core and continuous wrapper were then mapped, placed and routed
on AG10KL144 with the 30.72 MHz constraint:

| Post-route result | Bare FFT | Ping-pong FFT |
|---|---:|---:|
| Logic cells | 1,873 / 10,960 (17.1%) | 2,093 / 10,960 (19.1%) |
| LUTs | 1,656 / 10,960 (15%) | 1,865 / 10,960 (17%) |
| Registers | 747 / 10,960 (6%) | 811 / 10,960 (7%) |
| M9K block RAMs | 4 / 46 (8%) | 9 / 46 (19%) |
| 18x18 multipliers | 1 / 23 (4%) | 1 / 23 (4%) |
| Post-route Fmax | 68.942 MHz | 67.645 MHz |
| Worst setup slack | +18.047 ns | +17.769 ns |

The extra five M9Ks hold two complete 576-sample complex-Q15 symbols. Supra
initially rejected arithmetic chains crossing a 16-bit router boundary; the
equivalent segmented butterfly and bit-predicate saturation logic removed that
vendor-tool failure while retaining the measured one-LSB numerical agreement.

## Robust Wiener channel FIR and fixed-point equalizer

Commands:

```sh
make verilator-fpga-wiener-golden
make verilator-fpga-channel-wiener
make build-fpga-channel-wiener-ag10k
make verilator-fpga-equalizer-pcm
make build-fpga-equalizer-ag10k
```

The oracle captures 600 aligned frames at the time-interpolated-pilot,
adaptive-Wiener-coefficient, delayed-received-carrier, channel-estimate and
equalized-cell boundaries. The FIR uses Q2.14 coefficients and retains seven
fractional bits for time pilots and channel estimates. Its one time-multiplexed
18x18 multiplier reproduces both Dream outputs:

```text
verilator-channel-wiener frames=600 components=247696 cycles=9429919
q2.14-saturations=0 q15-worst-lsb=1 q15-mismatches=0
q7-worst-lsb=2 q7-mismatches=0 q7-tolerance=2 verdict=PASS
```

The equalizer implements complex division and channel magnitude with one hard
multiplier, restoring dividers and an iterative integer square root. It emits
signed-Q8.8 constellation components and unsigned-Q8.8 channel magnitude:

```text
verilator-equalizer-q8 frames=600 cells=123848 cycles=16728326
signal-mae-lsb=2.704 signal-worst-lsb=830
channel-mae-lsb=0.770 channel-worst-lsb=4 channel-tolerance=4 verdict=PASS
```

These equalizer figures are from the fully chained input: the channel estimate
is the Wiener RTL's serialized Q10.7 output, rather than the exact floating
oracle quantized independently at the equalizer input. Its bounded two-LSB
Wiener error accounts for the four-LSB worst channel-magnitude difference.
Large signal-domain outliers occur only when the estimated channel approaches
zero during acquisition. The decisive downstream test passes: the chained
fixed-point candidate and floating Dream reference each decode 844,800 samples
to the exact same PCM FNV-1a hash, `3c9faeef3836766f`.

The combined deterministic acceptance target also passes under emulated P4:

```sh
make fpga-p4-pcm-hash
```

It checks Wiener RTL, equalizer RTL, forced-backpressure framing, portable host
FDK parity, and emulated-MCU FDK parity in one run.

Both blocks physically fit and route on AG10KL144:

| Post-route result | Wiener FIR | Equalizer |
|---|---:|---:|
| Logic cells | 886 / 10,960 (8.1%) | 1,385 / 10,960 (12.6%) |
| LUTs | 710 / 10,960 (6%) | 1,008 / 10,960 (9%) |
| Registers | 415 / 10,960 (3%) | 803 / 10,960 (7%) |
| M9K block RAMs | 17 / 46 (36%) | 0 / 46 |
| 18x18 multipliers | 1 / 23 | 1 / 23 |
| Post-route Fmax | 72.270 MHz | 84.034 MHz |

At 30.72 MHz the measured average costs are about 0.512 ms per Wiener frame
and 0.908 ms per equalizer frame. Added to the 3.656 ms FFT, the verified data
plane remains far below the roughly 26.67 ms Mode-A symbol cadence. Separately
fitted upper-bound usage for ping-pong FFT + Wiener + equalizer is 4,364 logic
cells, 26 M9Ks and three multipliers; integration can share control/arithmetic
but must be fitted as a whole before this becomes a device commitment.

The robust path is intentional. Dream's published performance data shows that
linear frequency interpolation can lose roughly 7 dB away from pilots in a
multipath channel, while Wiener interpolation is uniform and about 1 dB ahead
of DFT interpolation. Linear RTL therefore remains a diagnostic baseline only.

## Joined channel/equalizer and physical DEQ1 link

The formerly independent Wiener, history-delay and equalizer blocks are now
one ready/valid pipeline. Its history RAM joins the older received-carrier row
to the current Wiener channel estimate, matching Dream's time-interpolation
delay. Forced stalls exposed and fixed a carrier-association bug that the
standalone block tests could not see:

```text
verilator-equalized-pipeline frames=600 cells=123848 cycles=17818013
q-saturations=0 signal-mae-lsb=2.704 worst=830 over8=11668
channel-mae-lsb=0.770 worst=4 over4=0 verdict=PASS
```

`drm_equalized_spi_tx.sv` is an FPGA-master, SPI-mode-0 transport at 7.68 MHz.
Each `DEQ1` frame has a 16-byte versioned header, signed Q8.8 I/Q, unsigned
Q8.8 channel magnitude, and CRC-16/CCITT-FALSE. The stronger link test samples
actual SPI clock and data edges for every cell, reconstructs the packets at the
simulated MCU boundary, and reports:

```text
verilator-equalized-link frames=600 cells=123848 cycles=42817190
q-saturations=0 signal-mae-lsb=2.704 worst=830 over8=11668
channel-mae-lsb=0.770 worst=4 over4=0 verdict=PASS
```

That reconstructed link capture decodes to exactly 844,800 PCM samples with
FNV-1a `3c9faeef3836766f` on both portable host FDK and the emulated P4 FDK.
Thus quantization, serialization, CRC parsing, MCU demap/FEC and xHE-AAC form
one exact connected gate rather than an inference from separate tests.

The integrated Wiener/history/equalizer/DEQ1 link fits AG16KL144A at 30.72 MHz:

| Resource | Used | Device total |
|---|---:|---:|
| Logic cells | 2,462 | 16,624 |
| LUTs | 1,922 | 16,624 |
| Registers | 1,265 | 16,624 |
| Block RAMs | 22 | 56 |
| 18x18 multipliers | 2 | 56 |
| Post-route Fmax | 82.864 MHz | 30.72 MHz constraint |

This remains an integration/capacity wrapper with serial test controls, not
the PCB top level. Its package assignments are fitting-only.

## Current limit

These results prove the simulation plumbing, raw capacity RTL cadence, real
Mode-A FFT, programmable Wiener frequency interpolation, fixed-point
equalization, physical DEQ1 SPI transport, S3 receiver compilation, and
downstream PCM parity for the saved recording. They do not yet prove the
complete autonomous FPGA receiver: acquisition/coarse/fine synchronization,
pilot extraction, time-domain pilot interpolation, adaptive Wiener coefficient
generation, and the final ADC/DDC/FFT/channel top-level schedule still require
integration and impaired-channel qualification. The current production RBF is
DDC-to-IQ only; the joined link fit must not be flashed as though it were the
complete ADC-to-DEQ1 image.
