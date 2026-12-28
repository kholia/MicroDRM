# DongleSDR Rev A

Open [DongleSDR.kicad_pro](DongleSDR.kicad_pro) in KiCad 10. The board is **35.33 × 19.5 mm**, with USB-C and SMA on opposite short edges. The connectors span roughly 49 mm end to end. The slim layout is smaller than the RTL-SDR Blog V3’s published 92 × 27 mm outline including connectors. [RTL-SDR Blog dimensions](https://www.rtl-sdr.com/rtl-sdr-blog-v4-dongle-initial-release/)

The PCB has **1.5 mm corner radii**. The [mechanical files](Mechanical/README.md) include the PCB STEP, editable SolidCraft enclosure, and print-ready base and lid.

The 64-pin **dsPIC33AK512MPS506-I/M7**, core buck inductor and bypass network follow the [Curiosity Nano reference](Reference/02-01294-R2_SCH.PDF). The PCB adds a **CH346C**, USB-C power and data, an AP2112K-3.3 supply, five ICSP pads and a Molex **73251-2120** 50 Ω SMA jack. Both the dsPIC and the bridge have local supply bypassing. Use the included project symbol and footprint tables. [Molex SMA drawing](https://www.molex.com/content/dam/molex/molex-dot-com/products/automated/en-us/salesdrawingpdf/732/73251/732512120_sd.pdf) · [WCH CH346C documentation](https://special.wch.cn/en/produce/)

All component footprints are on the **top side**. Assemble the edge-launch SMA at the board edge, where its ground tabs contact both faces.

## Primary clock

**Y2** is an **HCI TC32H4-25.000-33GNDTNL** 25 MHz, 3.3 V CMOS TCXO (LCSC C5119013). It drives **U1 pin 40 (RC1/OSCI/CLKI)** in External Clock mode. **C20** bypasses its supply with 100 nF and **R9** pulls its E/D-or-NC pad high through 10 kΩ. The dsPIC firmware uses a 160 MHz PLL output and an 80 MHz peripheral clock. **Y1** provides the CH346C's 24 MHz reference. [HCI datasheet](https://jlcpcb.com/api/file/downloadByFileSystemAccessId/8589838199678791680)

## RF input

The SMA sees a 49.9 Ω shunt termination. C19 AC-couples the input to a 10 kΩ / 10 kΩ bias divider referenced to filtered AVDD. R5 and C17 isolate the ADC sampling transients. U1 RA5/AD3AN0 is the ADC input. The first bench input is a low-level, externally filtered 170 kHz source for a +10 kHz complex output with the existing firmware. This is a direct low-IF input. Use an external tuner or analog bandpass filter for the RF band of interest.

## USB and programming

See [BRINGUP.md](BRINGUP.md) for first flash, UART bootloader integration, USB updates, and recovery.

- Fit **R4 (10 kΩ)** for UART bring-up. It selects CH346C mode 2 at power-up. UART0 is wired to dsPIC RB6/RP23 TX and RB7/RP24 RX. The existing capture script uses 2 Mbaud.
- For the SPI path, remove **R4**, power-cycle, and select CH346C mode 1 from the host. The dsPIC is the SPI host. SPI2 uses RB10/SCK2, RB11/SDI2 and RC9/SDO2. RC8 is chip select, RC6 is write-ready, RC7 is read-ready, and RC3 drives the read/write select. SPI transport and the host backend need firmware work. [WCH CH346 mode and SPI reference](https://www.mt-system.ru/upload/poluprovodniki/%D0%A1H346.pdf#page=17)
- J3 uses ICSP channel 1. Pads 1–5 are MCLR/VPP, target 3.3 V, GND, PGD1 and PGC1. When powering the board over USB, use the programmer’s target-voltage sense and disable programmer-supplied power.

The UART PoC defaults to the **506** fitted on this board. From the parent `DongleSDR` directory, build with `make docker` or with XC-DSC 4.00 on PATH and DFP pointing to the device pack's `xc16` directory.

```sh
make DFP="$DFP"
```

The standalone HEX is `build/donglesdr.hex` for native builds and `build/docker/donglesdr.hex` for Docker builds.

## Fabrication and verification

The four-layer board uses **1.57 mm nominal thickness** for the SMA launch. In1.Cu is a continuous ground reference with through-via clearances. The USB pair is short and routed on the front, with short branch connections for connector orientation. Confirm **90 Ω differential** with the fabricator’s actual stackup and adjust the line geometry if required. Specify filled and capped exposed-pad vias if you want to avoid solder wicking into those vias. The minimal prototype omits external USB and RF ESD clamps.

KiCad ERC and PCB DRC with schematic parity were run. USB enumeration, analog response, sustained throughput and current draw remain to be checked on a fabricated board.
