# DongleSDR Rev A bring-up

Rev A uses a dsPIC33AK512MPS506 and a CH346C USB–UART bridge. The current PoC streams I/Q over USB after an ICSP flash. USB firmware updates use the same UART wiring once the dsPIC33A MDFU bootloader and the application flash layout are integrated.

## First flash over ICSP

1. Fit **R4 (10 kΩ)** and power-cycle the board to select CH346C UART mode 2.
2. Connect a PICkit to **J3**. Select **dsPIC33AK512MPS506** and **ICSP channel 1**. If USB-C powers the board, disable programmer-supplied target power and use the programmer's voltage-sense connection. [Microchip dsPIC33A hardware setup](https://developerhelp.microchip.com/xwiki/bin/view/products/mcu-mpu/dspic/33a/getting-started-vscode/hw-config/)

   | J3 pad | Signal |
   | --- | --- |
   | 1 | MCLR/VPP |
   | 2 | Target 3.3 V sense |
   | 3 | GND |
   | 4 | PGD1 |
   | 5 | PGC1 |

3. Build the [standalone 506 HEX](README.md#usb-and-programming), then program and verify it with MPLAB IPE.
4. Using a low-capacitance probe, verify the **25 MHz** clock at **U1 pin 40 (CLKI)**. At 3.3 V check for a low at or below 0.66 V, a high at or above 2.64 V, and a **45–55%** duty cycle. If the app stalls on startup, check Y2 supply and clock before debugging the UART. [Microchip input and clock timing specifications](https://onlinedocs.microchip.com/oxy/GUID-E48B4A26-F201-4F0A-BCBA-16461582816A-en-US-4/index.html)
5. Open the CH346C UART0 port at **2 Mbaud, 8N1** with `capture.py`. With a filtered 170 kHz input at the SMA, expect a peak near +10 kHz in the captured I/Q.

## Integrate the UART bootloader

1. Start with Microchip's **dsPIC33A Single Image CRC UART Boot Demo** and retarget it to the **dsPIC33AK512MPS506**. Map UART1 TX to **RB6/RP23** and RX to **RB7/RP24**. Both signals already connect to CH346C UART0. [Microchip dsPIC33A MDFU examples](https://github.com/microchip-pic-avr-examples/dspic-bootloader-mdfu#dspic33a-single-image-crc-uart-boot-demo)
2. Configure the bootloader for **115200 baud, 8N1** and a short update window after reset. If no updater connects, boot the verified app. If verification fails, stay in update mode so the host can resend an image.
3. Reserve the bootloader's flash region and build the SDR app with the matching application linker layout. Use that demo's image-generation workflow to package the app as an MDFU `.img`. The standalone HEX from the first-flash procedure targets the normal reset address and is for direct ICSP programming.
4. Program and verify the bootloader HEX through J3. Keep a known-good bootloader HEX and a matching application image for recovery.

## Update an installed bootloader over USB

1. Stop `capture.py` or any serial monitor that has the CH346C UART0 port open. Keep USB-C connected and identify the UART0 serial device.
2. Install `pymdfu` in a Python environment. Substitute your port and image below. Reset the dsPIC and start the command during its boot window. Keep the USB connection powered until the tool reports success. [Microchip pymdfu CLI](https://github.com/microchip-pic-avr-tools/pymdfu#update-firmware)

   ```sh
   python3 -m pip install pymdfu
   pymdfu update --tool serial --port /dev/ttyACM0 \
     --baudrate 115200 --image donglesdr-506.img
   ```

3. Let the verified app start, or reset again if the bootloader waits for a reset. Reopen capture at **2 Mbaud** and check that I/Q frames are arriving without sequence gaps or CRC errors.

## Recovery

- **Updater times out.** Check R4, the UART0 port and baud rate. Close the capture process and retry during the reset window.
- **Transfer is interrupted.** Reset and retry with a matching known-good `.img`. Verify during bring-up that an interrupted transfer leaves the bootloader reachable.
- **Bootloader does not answer.** Use PICkit on J3 to reflash and verify the known-good bootloader. J3 also provides the path for flashing the standalone SDR PoC.

After reset-window updates work on hardware, an app command to reboot directly into the updater can eliminate manual reset timing.
