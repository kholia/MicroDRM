# MS9280 capture and decimation on a 2K FPGA

## Modern radio prototype

```text
RF preselector and gain → MS9280 → AGRV2KQ32 → ESP32-S3R8 → I²S DAC
```

The MS9280 samples RF. The **AGRV2KQ32** (LCSC C18208899) handles the
sample-rate conversion before the **ESP32-S3R8** sees the stream.
Decimation leaves DREAM and the audio codec on the S3, whose 8 MiB of
in-package octal PSRAM avoids a separate RAM chip and I/O supply. The
bare S3R8 uses external boot flash. This proof of concept implements the
ADC-to-S3 I/Q path and a diagnostic receiver. The
[V2 receiver](../README.md#v2--ms9280-and-agrv2kq32) uses this SPI stream
for DRM decoding and audio playback.
[Ruimeng ADC](https://cdn.promelec.ru/upload/items/2024/04/26/ruimeng-ms9280.pdf)
· [AGM CPLD](https://www.lcsc.com/product-image/C18208899.html)
· [Espressif datasheet](https://documentation.espressif.com/esp32_s3_datasheet_en.pdf#page=13)

The FPGA takes offset-binary samples and the ADC overrange bit at
30.72 MHz. Its four-phase mixer centers **7.68 MHz** and keeps both
sidebands. A third-order CIC divides by 640 to produce signed 16-bit I and
Q at 48 ksps. An analogue preselector is needed for this fixed-tuned
prototype. A tunable DDS and stronger filtering are future work.

### Build and verify

Run these commands from the ESP32-S3 project root with Docker, Icarus
Verilog and a C compiler.

```sh
make -C ms9280-2k-probe s3-link-check
make -C ms9280-2k-probe supra-q32
make -C ms9280-2k-probe s3-firmware
```

The simulator drives two unequal RF tones and one overrange pulse into
the parallel ADC inputs. The S3 packet parser checks the SPI capture
against a separate DDC instance. It verified **384 exact I/Q pairs**,
preserved the overrange bit and found **four missing blocks** after a
deliberate S3 stall. An FFT of the longest contiguous run recovered
the two offsets at −6 kHz and +3 kHz.

Supra 2026.09.b0 routed the AGRV2KQ32 build using **1,032 / 2,112 logic
elements and one of four M9K RAM blocks**. It reported **35.605 MHz
Fmax** against 30.72 MHz, +4.466 ns setup slack and +0.615 ns hold slack.
The worst setup path was ADC D9 into its capture register. The ADC
clock-to-data range in the SDC is provisional. The ESP-IDF 6.1 build
enables octal PSRAM and the USB Serial/JTAG console.

| Artifact | Location under `target/ms9280-2k-probe/` |
| --- | --- |
| Q32 fabric bitstream | `supra-agrv2kq32/ms9280_2k_s3.bin` |
| Q32 Supra programming package | `supra-agrv2kq32/ms9280_2k_s3_batch.bin` |
| Supra timing reports | `supra-agrv2kq32/alta_db/{setup,hold}_summary.rpt` |
| ESP-IDF application and flash arguments | `s3-firmware/ms9280_s3_link.bin` and `s3-firmware/flash_args` |

### Bench wiring and SPI protocol

Use a common ground, a 3.3 V digital interface and one external
3.3 V CMOS 30.72 MHz oscillator for both clock inputs. Connect the
MS9280's digital supply (DRVDD, pin 2) to 3.3 V and tie THREE_STATE
(pin 16) and STBY (pin 17) low. Follow the MS9280 datasheet for the
analogue supply, input bias and reference.
On the Q32, connect VDDA33 (pin 6) and VDD33 (pins 16 and 32) with
decoupling as shown in the AGM reference circuit. Program with Supra
using Compact JTAG (JTMS pin 24, JTCK pin 25), ground and the
programmer's target voltage reference. The AGM hardware reset is pin 4.
[AGM fabric and pinout guide](https://www.ag32mcu.com/wp-content/uploads/2025/06/MANUAL_AGRV2K_3.0.pdf#page=4)

The signal map matches the [Q32 pin file](supra/ms9280_2k_s3.vex).

| Signal | AGRV2KQ32 | Other end |
| --- | --- | --- |
| Capture clock | 1 | Same oscillator as MS9280 CLK, pin 15 |
| Fabric reset, active high | 2 | ESP32-S3 GPIO8, pull up on board |
| ADC D0–D9 | 7–15, 18 | MS9280 pins 3–12 in order |
| ADC overrange | 19 | MS9280 OTR, pin 13 |
| Armed DMA descriptor, toggle | 20 | ESP32-S3 GPIO9, pull down on board |
| SPI CS#, SCK, MOSI | 21, 22, 23 | ESP32-S3 GPIO10, GPIO12, GPIO11 respectively |

SPI is mode 0, MSB first, at 7.68 MHz. The FPGA sends one 136-byte
transaction for each toggle from the S3 when its RX DMA descriptor is
armed. The header is `IQ`, sample-pair count 32, one flags byte with
overrange in bit 0, and a big-endian 32-bit sequence number. The payload
is 32 big-endian signed I/Q pairs. Two FPGA packet slots absorb a short
stall. When they fill, the ADC keeps running and whole discarded blocks
show up as sequence gaps. The firmware requeues four internal DMA
buffers and reports the I/Q rate, framing errors, gaps, clipping and
each lane's peak once per second.
[ESP-IDF SPI slave driver](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/peripherals/spi_slave.html)

After programming the Q32, flash the S3 using ESP-IDF's esptool. Run
from the ESP32-S3 project root and set `PORT` to the connected S3's serial port.

```sh
cd target/ms9280-2k-probe/s3-firmware
python -m esptool --chip esp32s3 -p "$PORT" write-flash @flash_args
```

On the S3 console, expect 8,388,608 bytes of PSRAM, roughly 48,000 I/Q
pairs/s, and zero framing errors or sequence gaps. A low-level RF tone
a few kilohertz from 7.68 MHz should register in I and Q with zero
clipping. Restart the S3 after reprogramming the Q32 so the S3 resets
both ends of the readiness handshake. Physical ADC timing, SPI signal
integrity and live RF-to-audio performance still need an assembled-board
check.

## Earlier five-byte SPI probe

This scratch probe models a 30.72 MHz capture clock. The four-phase mixer
centers the input at 7.68 MHz and keeps both sidebands. A third-order CIC
decimates by 640 to 48,000 signed 16-bit complex I/Q pairs per second.
The SPI master frames each output in five bytes: an overrange flag and
seven-bit sequence number, followed by 16-bit I and Q words. The MCU must
receive the fixed-rate stream without backpressure. The SPI clock is
one quarter of the input clock.

Generic Yosys LUT4 synthesis reported 1,401 LUTs and 709 registers for
capture and downconversion, and 1,482 LUTs and 765 registers including
SPI. Netlist simulation produced 72 complete packets from two unequal
test tones on opposite sides of the nominal carrier. The output cadence
was one pair per 640 input samples. The two peaks appeared at +3 kHz and
−6 kHz. All received SPI payloads matched the capture-only build, with
no sequence gaps and one deliberately injected overrange flag.

## Run the checks

From the repository root, run `make -C ms9280-2k-probe check` with Yosys,
Python with NumPy, and a C++17 compiler available as `g++`. The Makefile
generates the stimulus, maps both RTL configurations to generic LUT4s,
and checks the resulting netlists. Logs and samples go to
`target/ms9280-2k-probe/`. Use `YOSYS=...` to select a different Yosys
command. Logic counts can vary with the tool version.

## Build the AG32VF407RGT6 fabric bitstream with Supra

From the ESP32-S3 project root, run:

```sh
make -C ms9280-2k-probe supra
```

The target runs `dhiru/supra` as a Linux amd64 container. The Makefile
pins the image digest and Docker pulls it automatically if needed.
Supra 2026.09.b0 runs setup for `AGRV2KL64`, maps both Verilog files with
`af_map`, then runs `--batch --mode NATIVE` for place and route.

```sh
out=target/ms9280-2k-probe/supra-agrv2kl64
sha256sum "$out/ms9280_2k_spi.bin" "$out/ms9280_2k_spi_batch.bin"
cat "$out/alta_db/setup_summary.rpt" "$out/alta_db/hold_summary.rpt"
```

The plain `.bin` is the fabric image and `_batch.bin` is the programming
package generated by Supra. The reference run used **832 / 2,112 logic
elements**, 532 LUTs and 765 registers, with zero block RAMs or PLLs.
At a 30.72 MHz ADC clock, post-route Fmax was **37.255 MHz**. Worst setup
and hold slack were **+5.710 ns** and **+0.615 ns**, respectively. Supra
reported 78.1% timing constraint coverage. The post-route result covers
the constrained ADC and internal paths.

The [LQFP-64 pin map](supra/ms9280_2k_spi.vex) is for a new bench fixture.
One external 30.72 MHz oscillator drives the ADC and `clk`. The
[SDC](supra/ms9280_2k_spi.sdc) assumes 23–27 ns for ADC clock-to-data and
board skew around the MS9280's 25 ns typical figure. Check those limits,
the pin assignments, and the SPI output timing on the assembled fixture.
[AGM fabric and pinout guide](https://www.ag32mcu.com/wp-content/uploads/2025/06/MANUAL_AGRV2K_3.0.pdf)
· [MS9280 datasheet](https://cdn.promelec.ru/upload/items/2024/04/26/ruimeng-ms9280.pdf)

## External PSRAM on the VF407

The AG32VF407RGT6 (C5336267) has 128 KiB SRAM. The 8 MiB shown in
the family datasheet applies to a VH variant. An external
APS6404L-SQN-SN (C5360304) supplies 8 MiB over SPI/QPI, with a
1.62–1.98 V supply and I/O. For a 3.3 V board, use the
APS6404L-3SQR-SN (C5333729) if available. Its 2.7–3.6 V operating
range covers the AGM rail. The 1.8 V part needs a 1.8 V rail and level
translation for SCK, CE# and DQ. In quad mode the DQ translator must
turn around between command and read data.
[AGM part table](https://datasheet.lcsc.com/datasheet/pdf/88aaa4be2f96abdb99159b28fc4c09b4.pdf?productCode=C5336267)
· [C5360304](https://jlcpcb.com/partdetail/APMemory-APS6404L_SQNSN/C5360304)
· [3.3 V part](https://jlcpcb.com/partdetail/APMemory-APS6404L_3SQRSN/C5333729)
· [AP Memory 3 V datasheet](https://www.apmemory.com/wp-content/uploads/APM_PSRAM_E3_QSPI-APS6404L-3SQR-v2.4-KGD_PKG.pdf)

For bring-up, one MCU SPI peripheral can read and write PSRAM in bursts,
leaving the fabric to capture and decimate. The existing FPGA SPI
stream can use the other MCU SPI peripheral. A custom quad-SPI controller
could use the fabric's remaining 1,280 logic elements and four RAM
blocks. It would need an MCU interface, read/write turnaround, bounded
bursts, and a combined timing run. The FPGA build above implements the RF
path and SPI stream; the PSRAM interface and MCU handoff are unverified
on hardware.

Reserve internal SRAM for DMA buffers and frequently accessed DSP state.
Use PSRAM first for bulk buffers and cold data. SPI capacity is enough
for storage, while access latency and the decoder's internal-SRAM
footprint determine whether live DRM decoding can meet its deadlines.

## Hardware scope

The probe assumes that ADC data are valid at the capture registers.
ADC timing, receiver performance under interference, and playback
through an actual MCU remain unverified.
The mixer has a fixed four-phase sequence. Tunable frequency coverage
requires a clock or mixer plan and analogue preselection.
