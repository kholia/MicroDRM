# Verilator + ESP emulator PCM checksum gate

This is the deterministic, network-free end-to-end acceptance path:

```text
known-good 778 kHz CS8 IQ
  -> host oracle acquisition/FFT and Wiener-input preparation
  -> Verilated fixed-point Wiener channel FIR
  -> Verilated fixed-point complex equalizer
  -> Verilated FPGA-master SPI mode-0 DEQ1 transmitter
  -> sample actual clock/data edges; validate DEQ1 header + CRC16
  -> convert Q8.8 cells to CRC-protected F32 DOFM at the MCU boundary
  -> frames embedded in the ESP32-P4 flash image
  -> esp-emu P4 execution
  -> MCU cell demap, FAC/SDC/MSC FEC, xHE-AAC and PCM accounting
  -> exact PCM sample count + FNV-1a checksum verdict
```

Run today's strict FPGA-to-MCU PCM gate from the repository root:

```sh
make fpga-p4-pcm-hash
```

The emulated RISC-V P4 and portable ARM64 host reference is 844,800 signed PCM
samples at 48 kHz stereo, with byte-order-sensitive FNV-1a hash
`3c9faeef3836766f`. The hash
covers decoded PCM samples, not a WAV container header; a WAV file containing
the same little-endian samples has the same audio but a different whole-file
checksum.

The original mismatch had two independent causes. Homebrew's ARM64 FDK used
architecture-specific fixed-point primitives while P4 used portable C
primitives, so their raw decoder PCM already differed. After selecting the
same `FDK_FORCE_PORTABLE_ARITH` profile, target-specific FMA contraction in
Dream's 32-to-48 kHz resampler caused another final-sample difference. That
translation unit now disables contraction with `-ffp-contract=off`; raw access
units and final PCM are bit-identical.

This target compiles the vendored FDK source for the host, requires the host
hash, and then runs the P4 firmware image against the same Verilator-produced
frames:

```sh
make verilator-esp-e2e-host-parity
```

This now passes. The normal optimized DSP paths remain available, but the ESP
FDK component explicitly selects the portable arithmetic profile so P4 and S3
cannot silently choose different coefficient layouts. Only the small audio
resampler translation unit is built with `-fno-fast-math -ffp-contract=off`, so
enabling fast math for OFDM/channel DSP cannot reintroduce PCM drift.

The older libxaac qualification result was `a1ab4abab775cc8b`. It belongs to a
different decoder and is retained only as historical evidence; it is not an
FDK-AAC acceptance value.

Useful constituent commands are:

```sh
make verilator-fpga-golden
make verilator-fpga-equalized-pipeline
make verilator-fpga-equalized-spi
make verilator-fpga-equalized-link-pcm
make -C mcu-pilot/fpga-ms9280-front-end build-esp-emulator-e2e
SKIP_BUILD=1 \
  mcu-pilot/fpga-ms9280-front-end/esp-emulator-p4/tools/run.sh
```

The last manual `SKIP_BUILD` form uses the capture already embedded in that
build directory. Prefer `make fpga-p4-pcm-hash`; it binds the link capture path
at configure time and cannot silently reuse the older transaction-level file.

The emulator target is P4 because the installed `esp-emu` v0.40.1 emulates
RISC-V ESP32-C3/C6/H2/P4/S31, not the Xtensa ESP32-S3. The exact same
`dream_esp32_decode_live_equalized()` boundary and FDK receiver used by the S3
firmware are linked here. This is therefore a strong functional firmware gate,
but physical S3 timing, AES3 instructions, PSRAM bandwidth and I2S still require
the real-board qualification target.

## Current honesty boundary

The fixed-point Wiener FIR, history-row join, complex equalizer, physical SPI
serializer, and all processing after equalization are exercised by Verilator
and `esp-emu`. The
Wiener output is serialized at its Q10.7 hardware boundary and consumed by the
equalizer; the equalizer's Q8.8 output—not the floating-point oracle—is what is
embedded in firmware. The chained quantization still produces the exact PCM
hash.

Acquisition, synchronization, FFT-to-pilot extraction/time interpolation, and generation of the
programmable Wiener coefficients remain host-assisted in this gate. Their RTL
blocks are qualified separately where present, but are not yet connected into
this single stream. Completing that front half does not change the
`build/verilator/candidate/equalized.frames` contract, MCU firmware, or final
checksum assertion. A green result today is therefore an exact proof of the
connected FPGA Wiener/equalizer-to-MCU chain, not yet of raw-IQ-to-PCM RTL.

No Wi-Fi, TCP, TAP, ESP-Hosted or emulated I2S is used in this gate. The
candidate capture is linked directly into the firmware image and read from
emulated flash; PCM is hashed before any sink callback. `esp-emu` may initialize
its default network backend internally, but this firmware never initializes a
network stack or sends a packet. Network and audio-device timing are therefore
absent from the decoder test.
