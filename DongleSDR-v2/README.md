# DongleSDR-v2

A 54 × 27 mm four-layer carrier for the Waveshare **Core2350B2 with 8 MiB PSRAM**. The module runs the existing MicroDRM receiver and supplies USB audio, CAT and diagnostics through its native USB port. The carrier has rounded 1.5 mm corners, USB-C and a bias-tee SMA on opposite ends, and top-side assembly. The edge-launch SMA solders to ground pads on both faces.

- [KiCad 10 project](HW/DongleSDR-v2.kicad_pro) · [schematic](HW/DongleSDR-v2.kicad_sch) · [PCB](HW/DongleSDR-v2.kicad_pcb)
- [Core2350B2 footprint](HW/DongleSDR-v2.pretty/Core2350B2.kicad_mod) · [module STEP](HW/DongleSDR-v2.3dshapes/Core2350B2.step) · [SolidCraft source](HW/DongleSDR-v2.3dshapes/Core2350B2.solidcraft)
- [Assembled carrier STEP](HW/DongleSDR-v2.step) · [KiCad 3D preview with Berg strips](HW/Mechanical/DongleSDR-v2-Assembly.png) · [Enclosure and print files](HW/Mechanical/README.md)

## Assembly

Use a 1.57 mm carrier PCB for **J2, Amphenol RF 132289**. Its footprint adapts KiCad's 132289 land pattern with a 0.26 mm copper setback at the seating edge. The assembled STEP includes the published KiCad model for this exact part. **J1** is the GCT USB4105 from the original dongle. [Amphenol drawing](https://www.mouser.com/datasheet/2/18/1/amphs06501_1-2259276.pdf) · [SMA STEP from KiCad](https://gitlab.com/kicad/libraries/kicad-packages3D/-/raw/master/Connector_Coaxial.3dshapes/SMA_Amphenol_132289_EdgeMount.step)

Mount U1 component side up with the ribbon connector toward USB-C. Align its four corner ground holes and the carrier's marked bottom-left **P1.1** when viewing the carrier from above with USB-C on the left. The 3D view shows four 2 × 8, 2.54 mm Berg strips with 0.64 mm square posts and 2.54 mm high plastic carriers. Use posts with at least 6.05 mm above the carrier PCB and 2.40 mm below it, and hold the module PCB at a 3.50 mm standoff while soldering. The plastic strips seat against the carrier, leaving about 0.96 mm above the strips. Trim posts to the modeled height if needed for the enclosure. Solder all connected pins on both PCBs. Unused posts can be omitted. Leave the module's ribbon connector empty during carrier operation. [Waveshare assembly drawing and pinout](https://www.waveshare.com/product/raspberry-pi/core2350b.htm)

The module STEP uses Waveshare's 25.40 mm square outline and 2.54 mm pitch. It models 64 × 1.00 mm through bores and uses a 1.60 mm substrate plus approximate package envelopes. Its Z origin is the module PCB underside. The header STEP is attached to the U1 footprint in four positions. [Waveshare module dimensions](https://www.waveshare.com/img/devkit/Core2350B0/Core2350B0-details-size.jpg)

The resistors and capacitors use KiCad's 1206 hand-solder footprints. The carrier routes USB power at up to 0.45 mm and the SMA feed at 0.68 mm. The USB connector escapes stay narrower. Rounded bends are editable KiCad arcs, and selected pads use native curved teardrops. [KiCad PCB Editor manual](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html)

## Stackup and SMA bias tee

| Copper layer | Use |
| --- | --- |
| F.Cu | Components, RF and USB routing, and ground pour |
| In1.Cu | Ground reference plane for top-layer RF and USB |
| In2.Cu | Ferrite-filtered USB 5 V plane feeding the module and SMA bias fuse |
| B.Cu | Ground pour, raw USB VBUS, USB-C CC crossovers, and the 3.3 V feed to the ADC bias network |

Both inner layers are dedicated planes. All tracks are on the outer copper layers. The 3.3 V feed runs from U1 P2.16 to C3 and R4. **F1** protects the antenna branch of **`VBUS_FILT`**. **C5 (100 nF, 25 V)** blocks antenna DC ahead of the 49.9 Ω termination. **L1** is a **Sunlord SWPA4030S331MT**, a shielded **330 µH** choke in a **4 × 4 × 3 mm** package. It feeds the SMA center from the fused 5 V branch through **JP1**. Its specified minimum self-resonant frequency is **6.8 MHz**. C7 bypasses the fused rail, and D1 clamps the choke's negative turn-off transient. [Robu SKU R114050](https://robu.in/product/swpa4030s331mt-sunlord-330uh-0-25a-20-5-2ohm-shielded-wirewound-power-inductor-smd/) · [Sunlord datasheet](https://www.ic112.com/uploads/pdf/20171019/SWPA6028S3R3MT.pdf#page=9) · [Nexperia PMEG1020EA](https://assets.nexperia.com/documents/data-sheet/PMEG1020EA.pdf)

**F1 is a Polytronics SMD0805P002TF** on an 0805 hand-solder footprint. Its room-temperature ratings are **20 mA hold** and **60 mA trip**. The hold rating falls to **14 mA at 60 °C**. The fuse trips thermally, with up to **1.5 s at 100 mA** in the datasheet test. A coax short can interrupt USB power before the fuse trips. [Robu SKU R185000](https://robu.in/product/smd0805p002tf-pttcpolytronics-tech-60v-20ma-0805-resettable-rohs/) · [Polytronics datasheet](https://robu-prod-media.s3.ap-south-1.amazonaws.com/uploads/2024/11/C495352.pdf)

**Bias is off with the cap removed.** With USB unplugged, fit a standard **2.54 mm two-pin shunt** on the right-angle header marked **5V BIAS**. Budget **up to 10 mA** for the antenna. At 10 mA, the fuse and choke can drop about **0.75 V** using the room-temperature datasheet limits of 70 Ω for the fuse after reflow and 5.2 Ω for the choke. Verify the antenna's minimum supply voltage under load. Leave JP1 open with externally powered coax to avoid feeding voltage back onto the USB rail. The [service guide](HW/Mechanical/README.md) shows how to access JP1. [Samtec shunt example](https://www.samtec.com/products/snt-100-bk-g)

Before connecting an active antenna, verify the SMA DC voltage with JP1 open and then fitted. With JP1 fitted, check the voltage across a **510 Ω, ¼ W** load, then with the intended antenna. The ADC node should stay near 1.65 V in both jumper settings. The current receiver firmware declares 100 mA over USB. Check total USB draw with the receiver and antenna powered together.

## USB power filter

**FB1** is a Murata BLM31PG121SN1L 1206 ferrite bead in series with USB 5 V. It is rated **120 Ω at 100 MHz** with **20 mΩ maximum initial DC resistance**. **C8 (100 nF)** bypasses raw VBUS on the connector side, and **C1 (1 µF)** bypasses `VBUS_FILT` at the module side. The bead targets high-frequency supply noise. Check module-side ripple and USB start-up on the first board. [Murata BLM31 specification](https://www.murata.com/products/productdata/8796739698718/ENFA0006.pdf?1586786414000=) · [Analog Devices ferrite-bead application note](https://www.analog.com/en/resources/app-notes/an-1368.html)

## Bring-up

| Carrier connection | Core2350B2 pin |
| --- | --- |
| USB-C D− / D+ | P2.7 / P2.9 |
| Filtered USB 5 V / analog bias 3.3 V | P2.15 / P2.16 |
| BOOT / RST | P2.5 / P2.11 |
| SMA input after termination, coupling and bias | P4.13, GPIO42 / ADC2 |

The `SW_RP2350` Core2350B2 receiver firmware samples **P2.4 (GPIO46 / ADC6)**. To use it on this carrier, move the conditioned RF connection from P4.13 to P2.4.

The carrier uses two independent 5.1 kΩ USB-C CC pull-downs. The module already has the USB data series resistors. R4 and R5 divide the module's 3.3 V rail to about 1.65 V. C6 (100 nF) and C9 (10 µF X7R) bypass this DC node to ground. R7 (2.2 kΩ) feeds it into the RF path after the 10 nF coupling capacitor, keeping the bypass capacitors off the signal path. The 33 Ω series resistor and 100 pF shunt sit at GPIO42. The module supplies ADC_VREF through its own 220 Ω and 2.2 µF filter. Feed the SMA from a low-level, band-filtered MW source. [Waveshare module schematic](https://files.waveshare.com/wiki/Core2350B0/Core2350B.pdf)

1. With USB disconnected, short **BOOT** to **GND**. Connect USB-C, release BOOT, and look for the **RP2350** drive. To enter BOOTSEL with USB already connected, hold BOOT at ground while briefly grounding **RST**, then release BOOT.
2. Build and flash the PSRAM diagnostic. Send `a` to its serial port and confirm 8 MiB.
3. Flash the receiver UF2. It starts in AM at 792 kHz. Start audio and tune via CAT.

Run from the repository root. The UF2s appear in `SW_RP2350/build/`.

```sh
make build-rp2350-core2350b-psram
make build-rp2350-core2350b-sbr-lite-usb24 RP2350_USB_CLOCK=336
make listen LISTEN_BOARD=core2350b
python3 SW_RP2350/cat_drm.py --port /dev/ttyACM0 --khz 1000 --mode b --wait-lock 15
```

### Core voltage and overclocking

The Core2350B2 powers the RP2350B core from the chip's programmable regulator. The carrier supplies USB 5 V to the module, and the module's separate 3.3 V rail supplies the I/O and ADC bias. At boot, the firmware sets the core voltage, waits for the regulator to report that its output is in regulation, then raises the system clock. The ADC keeps its 48 MHz clock from the USB PLL. [Waveshare module schematic](https://files.waveshare.com/wiki/Core2350B0/Core2350B.pdf) · [Firmware clock setup](../SW_RP2350/usb_clocks.rs)

The receiver profiles use **336 MHz at 1.20 V** or **384 MHz at 1.30 V**. Both exceed the module's 150 MHz rating. Run the stock-clock PSRAM diagnostic first, then qualify each module with the diagnostic for its intended clock. These commands build the 384 MHz diagnostic and receiver with trial QMI timings.

```sh
make build-rp2350-core2350b-psram \
  CORE2350B_PSRAM_CLOCK=384 CORE2350B_CORE_MV=1300 CORE2350B_QMI_PROFILE=trial
make build-rp2350-core2350b-sbr-lite-usb24 \
  RP2350_USB_CLOCK=384 CORE2350B_CORE_MV=1300 CORE2350B_QMI_PROFILE=trial
```

Run `a` on the diagnostic to test PSRAM. After flashing the receiver, use `make debug` to confirm `sys=384 MHz`, `adc=48 MHz` and `core-mV=1300`. The `core-mV` field is the regulator setting. [Core2350B2 firmware notes](../SW_RP2350/README.md#waveshare-core2350b2)

KiCad ERC and DRC with schematic parity reported zero findings. USB and RF bring-up remain to be verified on hardware.
