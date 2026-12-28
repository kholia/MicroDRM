# FPGA-to-ESP32-S3 equalized-cell link

`DEQ1` is the user-mode transport between the AGM FPGA and ESP32-S3. The FPGA
is the SPI master; the S3 is the slave. It uses SPI mode 0, MSB-first, at
7.68 MHz with one complete DRM OFDM symbol per chip-select assertion.

## Wiring

| Signal | FPGA direction | ESP32-S3 default |
|---|---:|---:|
| SPI clock / configuration DCLK | output after configuration | GPIO41 |
| SPI data / configuration DATA0 | output after configuration | GPIO42 |
| user-mode chip select, active low | output | GPIO9 |
| ground | -- | GND |

GPIO41 and GPIO42 are driven by the S3 only during passive-serial FPGA
configuration. The loader releases them to high impedance before the fabric's
delayed output enable expires. GPIO9 is not part of configuration.

## Version 1 frame

All multi-byte integers are big-endian. The CRC covers the header and payload,
uses polynomial `0x1021`, initial value `0xffff`, no reflection and no final
XOR (CRC-16/CCITT-FALSE).

| Offset | Bytes | Meaning |
|---:|---:|---|
| 0 | 4 | ASCII `DEQ1` |
| 4 | 1 | version, `1` |
| 5 | 1 | DRM robustness mode |
| 6 | 1 | DRM spectrum occupancy |
| 7 | 1 | format, `1` = Q8.8 cells |
| 8 | 4 | monotonically increasing symbol sequence |
| 12 | 2 | cell count, 1..511 |
| 14 | 2 | signed symbol ID |
| 16 | 6 x count | signed I Q8.8, signed Q Q8.8, unsigned channel magnitude Q8.8 |
| final | 2 | CRC-16/CCITT-FALSE |

The largest legal transaction is 3,084 bytes. At 7.68 MHz a typical 207-cell
Mode-A frame occupies about 1.31 ms, comfortably below its 26.67 ms symbol
period. Inter-byte pauses are legal while chip select remains asserted.

The receiver rejects bad magic, version, format, length and CRC before
exposing a cell to Dream. Isolated corrupt frames are discarded; sequence gaps
are counted and logged so signal loss and physical-link faults remain visible.

## Repeatable gates

From the repository root:

```sh
make verilator-fpga-equalized-spi
make verilator-fpga-equalized-link-pcm
make fpga-p4-pcm-hash
```

The link gate samples actual SPI edges, invokes the same portable parser used
by the S3 firmware, flips a payload bit to prove CRC rejection, truncates a
frame to prove length rejection, and reconstructs all 600 saved symbols. The
P4 gate then requires 844,800 PCM samples and exact FNV-1a
`3c9faeef3836766f` after MCU demap/FEC/FDK xHE-AAC.

The currently generated production RBF is DDC-to-IQ only. These gates validate
the downstream channel/equalizer/link RTL and receiver endpoint, but they do
not make that RBF a complete autonomous receiver image.
