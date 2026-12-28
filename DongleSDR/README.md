# DongleSDR

The [Rev A KiCad dongle](HW/README.md) uses a dsPIC33AK512MPS506 clocked by a 25 MHz TCXO, a CH346C USB–UART bridge, and an SMA input opposite USB-C.

A 160 kHz analog IF becomes a nominal **40 ksample/s complex** stream over USB. The original **dsPIC33AK512MPS512** breadboard setup uses a **CH343** USB–UART bridge with 3.3 V logic. [dsPIC datasheet](https://onlinedocs.microchip.com/oxy/GUID-E48B4A26-F201-4F0A-BCBA-16461582816A-en-US-4/index.html) · [WCH CH343 specifications](https://www.wch.cn/products/CH343.html)

```text
160 kHz low IF → ADC3 @ 640 ksample/s → DMA0 circular SRAM buffer
  → Fs/4 complex mixer + FIR /16 → DMA1 → UART1 @ 2 Mbaud → USB–UART → host
```

SCCP1 triggers each conversion. DMA0 raises one interrupt per 1,024 samples (1.6 ms). The fixed-point DDC folds the symmetric FIR, uses the four-phase mixer’s sign changes and zero terms, and computes only retained outputs. DMA1 sends frames directly from the output buffers. The CPU enters Idle between blocks. On the dongle, PLL1 drives the CPU at 160 MHz and the ADC clock generator at 80 MHz. The two DMA channels handle sample and byte transfers. The CPU handles filtering, framing and DMA setup.

The FIR targets ±12 kHz around the 160 kHz IF. Its quantized coefficients give at least 55 dB rejection from 28 kHz offset onward in a numerical frequency sweep. The stream carries signed 16-bit I followed by signed 16-bit Q for each sample. A positive IF offset lands at a positive complex baseband frequency. Each block carries 64 pairs. Framing brings the link load to 170 kB/s, or 85% of a 2 Mbaud 8N1 UART.

## Build and capture

With Docker running and its Buildx plugin available, run this from the repository root.

```sh
make -C DongleSDR docker
```

The container downloads and verifies XC-DSC 4.00 and DFP 1.3.185, builds the firmware, and runs the DSP and stream parser tests. It exports the HEX, ELF, and linker map to `DongleSDR/build/docker/`. The compiler bundle is Linux x86-64, so the build uses `linux/amd64` and needs amd64 emulation on ARM hosts.

For a native build, use Microchip’s no-cost XC-DSC 4.00 and the dsPIC33AK-MP device pack. The DSP and host tests also run with a regular GCC or Clang host compiler. [XC-DSC downloads and source](https://www.microchip.com/en-us/tools-resources/microcontroller-microprocessor-tools/mplab-xc-compilers/xc-dsc) · [Device packs](https://packs.download.microchip.com/)

```sh
cd DongleSDR
make XC_DSC=/path/to/xc-dsc-gcc DFP=/path/to/dsPIC33AK-MP_DFP/version/xc16
make check
```

Program `build/docker/donglesdr.hex` (Docker) or `build/donglesdr.hex` (native) via ICSP using a compatible programmer and MPLAB IPE. See the [dongle bring-up steps](HW/BRINGUP.md) for Rev A. For the original breadboard, add `MCU=33AK512MPS512` to the native make command, flash `build/33AK512MPS512/donglesdr.hex`, and use the following wiring.

| dsPIC signal | Connection |
| --- | --- |
| RA5 / AD3AN0 | Low-impedance, anti-aliased analog IF biased at AVDD/2 |
| RB6 / RP23 / UART1 TX | CH343 RXD, 3.3 V logic |
| Board ground | CH343 ground and IF source ground |

Set the CH343 UART I/O supply (VIO) to 3.3 V. Use WCH’s reference circuit for USB and power wiring for the selected package. Only the CH343 RXD signal is needed for this one-way stream. WCH rates the CH343 at up to 6 Mbaud. [WCH CH343 UART and supply notes](https://www.wch.cn/bbs/thread-127960-1.html)

For first power-up, use a 170 kHz sine wave and confirm about 0.5 Vpp centered at AVDD/2 at the ADC pin. Filter the analog input before sampling, especially energy above the 320 kHz Nyquist limit. This front end expects a generator or an external low-IF stage. For accurate frequency measurements, calibrate the actual sample rate against a known tone. The breadboard uses the internal FRC, and the dongle uses its TCXO.

Install `pyserial` in your Python environment and capture from the bridge’s serial port.

```sh
python3 capture.py --port /dev/ttyUSB0 -o capture.iq
```

Use the serial device for the bridge. On macOS look under `/dev/cu.*`. WCH provides a macOS VCP driver if needed. [WCH macOS driver](https://www.wch.cn/downloads/CH34XSER_MAC_ZIP.html)

Open the file as little-endian interleaved int16 I/Q at 40 ksample/s. Expect a peak near +10 kHz for the 170 kHz tone and near −10 kHz for 150 kHz. Ctrl-C finishes capture and reports sequence gaps and CRC errors. The bridge link runs continuously without flow control. The capture file joins valid payloads across gaps, so use the reported counters to assess continuity.

## Frame and bring-up checks

The 272-byte frame contains an 8-byte sync word (`44 53 44 52 89 49 51 01`), a little-endian uint32 block sequence, 256 bytes of little-endian I/Q, and a little-endian IEEE CRC-32 over sequence and I/Q. The host resynchronizes after a damaged frame. A busy TX channel drops the current block and increments `tx_drops`. A DMA error or a missed ADC processing deadline stops sampling and leaves details in `capture_fault` for debugger inspection. Reset to resume.

Built with XC-DSC 4.00 and dsPIC33AK-MP DFP 1.3.185. The linked image uses about 4 KiB program memory and 9.3 KiB static RAM. Host tests cover signed tone placement, stopband alias rejection, CRC and stream resynchronization. Hardware throughput, DMA timing and current draw remain to be measured. On the bench, verify the FFT peak and a sustained capture with zero gaps or CRC errors, then measure board and bridge current separately during streaming.
