# FPGA `DFT1` transport

`DFT1` is the production FPGA-to-ESP32-S3 boundary. The FPGA is the SPI
master and sends one complete post-FFT DRM Mode-A symbol per transaction.
SPI is mode 0, MSB first, at 7.68 MHz. `CS_N` is low for the complete frame.

All multibyte integers and Q15 components are big-endian:

| Offset | Bytes | Meaning |
|---:|---:|---|
| 0 | 4 | ASCII `DFT1` |
| 4 | 1 | protocol version, currently 1 |
| 5 | 1 | robustness mode, 0 for Mode A |
| 6 | 1 | spectrum occupancy, 2 for the 10 kHz service |
| 7 | 1 | format flags, 1 means signed complex Q15 |
| 8 | 4 | symbol sequence |
| 12 | 2 | carrier count, currently 205 |
| 14 | 2 | signed incremental time correction, currently 0 |
| 16 | `count * 4` | signed Q15 real then signed Q15 imaginary |
| final | 2 | CRC-16/CCITT-FALSE over header and payload |

The production frame is 838 bytes and the average link load is 31,425 bytes/s
at 37.5 Mode-A symbols/s. The FPGA waits through the first 108 acquired
symbols (2.88 seconds) before enabling transport so an acquisition transient
cannot seed a persistent false pilot lock in the S3 receiver.

The S3 requires the transaction length to match the count exactly, checks the
magic/version/format and CRC before exposing any carrier to Dream, discards
malformed frames, and reports sequence gaps. `time_correction` is an
incremental sample-slip indication—not the fixed FFT-window advance—and must
therefore remain zero for the current fixed-window frontend.

The executable wire gate is:

```sh
make verilator-fpga-mode-a-fft-spi
```

It checks all 205 carriers, transaction length, header fields and CRC, then
proves that a deliberately corrupted frame is rejected.
