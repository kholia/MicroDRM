# Ferrite loopstick to CH32H417 or STM32H7 ADC

The untuned 370 µH ferrite loopstick feeds a J310 source follower for broadband medium-wave reception. The follower and ADC have separate DC operating points. Take the signal from the J310 source pin, at the **top** of its source resistor, and AC-couple it to the ADC's own midpoint bias.

```text
                                +VBAT (3.7 V nominal, 4.2 V max)
                                |                  100 nF
                                o------------------||---- GND
                                |
                             +--D---+
LOOP o----||----1 k----o-----G J310 |
     |   1 nF          |     +--S---+
   370 uH              |        |            100 nF
     |                 1 Meg    o------------||----------o----> RF_BIASED
    GND                |        |                        |
                       GND      1 k                      100 k
                                |                        |
                                GND                      VBIAS
```

```text
3.3 V analog ---- 10 k ----o---- 10 k ---- GND
                           |
                           o---- VBIAS (1.65 V)
                           |
                           100 nF
                           |
                           GND
```

Use a common ground for the battery, RF front end, and MCU analog ground. Connect the J310 drain directly to the battery positive terminal and place the 100 nF bypass capacitor close to the drain. Check the J310 pinout for the actual manufacturer and package. Place the gate coupling capacitor and 1 MΩ resistor close to the gate, and keep the loopstick and gate traces short. Power the ADC analog rail from a regulated 3.3 V supply that holds regulation down to the design's battery cutoff. Take the ADC bias from that rail.

## J310 bias and broadband input

The 1 nF input capacitor passes RF from the loopstick to the gate while blocking DC. Mount the series 1 kΩ damping resistor close to the gate pin. It suppressed a simulated oscillation around 3.6–3.9 MHz that appeared without gate damping with the 1 kΩ and 470 Ω source resistors. The 1 MΩ resistor holds the gate near ground at DC. Current through the source resistor raises the source above ground and sets a negative gate-to-source voltage.

The default source resistor is **1 kΩ**, drawing about 2.55 mA in the nominal model. The onsemi J310 specifies a wide gate cutoff voltage range of −2 to −6.5 V, so measure `VS` and check for compression at the largest expected RF input and lowest operating battery voltage. A single cell can discharge below its 3.7 V nominal rating. Extend the sweep to the actual cutoff if operation below 3.7 V is required. [onsemi J309/J310 datasheet](https://www.onsemi.com/pdf/datasheet/j309-d.pdf)

The decks use 30 Ω as an illustrative series coil loss. Winding and wiring capacitance can shape the measured response, so characterize the assembled front end over the MW band. Probe the buffered node to limit loading on the loopstick.

## ADC bias and acquisition

- With a 0–3.3 V ADC input range, the 10 kΩ divider provides 1.65 V. For a different range, set VBIAS to its midpoint. Verify the operating input range and absolute pin limits for the exact MCU and reference configuration.
- Connect RF_BIASED to the MCU ADC for direct drive or to the gain stage input below. The 100 kΩ resistor gives RF_BIASED its DC return and the 100 nF output capacitor blocks the J310 source's DC voltage. Together with the bias divider, the 100 kΩ resistor presents about 105 kΩ at DC, so input and board leakage can shift the midpoint. Check the DC level and peak swing with sampling active, and allow several coupling time constants for startup settling (about 50 ms as a starting point with these values).
- Use an external analog channel on the CH32H417's **12-bit ADC**. WCH lists a typical 4.5 pF sample-and-hold capacitor and a maximum 1.5 kΩ sampling switch resistance. Check the acquisition-time equation in the ADC characteristics against the configured ADC clock and effective drive impedance. [WCH CH32H417 datasheet](https://www.wch-ic.com/downloads/CH32H417DS0_PDF.html)
- On STM32H7, choose acquisition time for the exact part, ADC clock, resolution, and source impedance. Start with a single timer-triggered channel, then check for conversion changes as you vary acquisition time or add channels. If the follower cannot settle the pin at the required rate, use a dedicated ADC driver or qualify a small series resistor and local capacitor together. Each adds RF loading or settling constraints. [ST AN5354](https://www.st.com/resource/en/application_note/dm00628458-getting-started-with-the-stm32h7-series-mcu-16bit-adc-stmicroelectronics.pdf)
- For real RF sampling through 1.7 MHz, set the actual conversion rate above 3.4 MS/s and leave margin for the analog anti-alias filter. Check that the configured MCU and ADC sustain the conversion rate and acquisition time together.

## Selectable gain after the J310

```text
RF_BIASED -------------------|+\
                             |  >----o----33 ohm----> MCU ADC pin
                      o------|-/     |
                      |              |
VBIAS ------ 1 k -----o----- 3 k ----o
```

Power the op amp from the regulated 3.3 V rail and bypass it at its supply pins. The non-inverting gain is 4 V/V with the 3 kΩ feedback resistor. Short the 3 kΩ resistor for unity gain, the starting setting at the site with the 792 kHz station. Feedback senses the op amp output before the 33 Ω ADC isolation resistor. Verify settling with the MCU sampling. The OPA365 is a candidate with 50 MHz typical gain bandwidth and 4.6 mA typical supply current. [TI OPA365 datasheet](https://www.ti.com/lit/ds/symlink/opa365.pdf)

The gain deck uses a one-pole behavioral model with output limits 100 mV inside the 3.3 V supply rails. With a 1 mV peak, 1 MHz induced signal and the 792 kHz blocker off, the simulated ADC swing rises from 1.78 mVpp at unity to 7.10 mVpp at 4×. With a 100 mV peak induced blocker, the total ADC swing at 4× is about 0.70 Vpp. With a 600 mV peak blocker, unity gain gives about 1.01 Vpp and 4× clips. Check the combined peak swing at RF_BIASED with the local station's modulation before enabling 4× gain.

## LTspice

Keep the simulation decks and shared include together. Open a `.cir` file in LTspice, run it, and open the SPICE Error Log for the `.meas` results. The AC and single-tone transient decks sweep the battery through 3.7, 4.0, and 4.2 V. The shared include embeds a nominal J310 model and represents the ADC pin with a 10 pF static load. ADC switch kickback, quantization, power-up sequencing, part spread, and actual antenna pickup are outside the model.

| File | What to inspect |
| --- | --- |
| [AC sweep](loopstick_j310_ac.cir) | Plot `V(adc)/V(emf)` for induced coil EMF to ADC transfer, and `V(source)/V(gate)` for the follower alone. The log reports the gain range from 530 kHz to 1.7 MHz and spot gains at 792 kHz and 1 MHz. |
| [Transient](loopstick_j310_tran.cir) | The input is a 1 MHz, 1 mV peak induced coil EMF. Plot `V(loopstick)`, `V(source)`, and `V(adc)`. Use `V(adc,bias)` to see the RF swing around midscale. |
| [Two-tone IP3](loopstick_j310_ip3.cir) | Reports per-tone output, IM3 in dBc, and the lower of the two extrapolated output intercepts in dBV at the ADC node. |
| [792 kHz blocker](loopstick_j310_blocker.cir) | Sweeps the input blocker level at 3.7 V and reports the 1.022 MHz wanted tone, 1.584 MHz harmonic, and ADC voltage limits. |
| [Post-buffer gain](loopstick_j310_gain.cir) | Compares unity and 4× gain with a 1 MHz wanted tone and a 792 kHz blocker. Plot `V(adc)` before gain and `V(adc_gain)` at the MCU pin. |
| [Shared circuit and parameters](loopstick_j310_core.inc) | Change coil inductance and loss, default source resistance, or ADC pin capacitance here. Set the RF stimulus in the selected deck. |

The older `sim-results.png` screenshot shows the previous tuned circuit. Use the current decks and saved transient plot settings for the broadband circuit.

### Broadband gain in LTspice 26.0.2

With the default 1 kΩ source resistor, the modeled gain from induced coil EMF to ADC pin is about 0.86–0.99 V/V from 530 kHz to 1.7 MHz over the 3.7–4.2 V battery sweep. It is about 0.87 V/V at 792 kHz and 0.89 V/V at 1 MHz. In the transient run, a 1 mV peak input at 1 MHz gives 1.78 mVpp at the ADC around 1.65 V. The field-to-output response also depends on the loopstick's frequency-dependent pickup and orientation.

The broadband IP3 deck drives the loopstick at 1.021 MHz and 1.023 MHz. At 80 mV peak per tone, the model gives these output intercept estimates at the ADC node. At 150 mV per tone and 3.7 V, the apparent intercept drops for every resistor, so use the measured spur levels to compare that stronger-input case.

| Source resistor | OIP3 estimate at 3.7 V | OIP3 estimate at 4.2 V |
| --- | ---: | ---: |
| 1 kΩ | 25.4 dBV | 25.2 dBV |
| 680 Ω | 24.1 dBV | 24.0 dBV |
| 470 Ω | 22.8 dBV | 22.7 dBV |
| 270 Ω | 20.8 dBV | 20.7 dBV |

### Testing the local 792 kHz station

The blocker deck holds the wanted signal at 100 µV peak of induced loopstick EMF at 1.022 MHz. It sweeps the 792 kHz blocker from zero to 600 mV peak at 3.7 V. Compare harmonic levels and changes in wanted amplitude against the no-blocker run for each resistor.

| Source resistor | 1.584 MHz harmonic at 100 mV blocker | 1.584 MHz harmonic at 600 mV blocker | Wanted gain change at 600 mV blocker |
| --- | ---: | ---: | ---: |
| 1 kΩ | 51 µVrms | 6.25 mVrms | −0.71 dB |
| 470 Ω | 63 µVrms | 3.34 mVrms | −0.53 dB |
| 270 Ω | 75 µVrms | 1.62 mVrms | −0.44 dB |

At 600 mV peak, 270 Ω cuts the second harmonic by about 12 dB relative to 1 kΩ. The harmonic is still about 31 times the wanted tone's voltage in this test. At 100 mV peak, 1 kΩ produces less second harmonic. Measure the received 792 kHz level at the buffered output with the ADC sampling and include peaks from the station's modulation when checking headroom.

Rotate the ferrite rod for minimum 792 kHz pickup, starting with an end of the rod pointed toward the station. Check wanted stations in that orientation too. If the carrier is still too strong and 792 kHz can be sacrificed, evaluate a switchable 792 kHz rejection filter ahead of the J310. For simultaneous capture of 792 kHz and weaker stations, increase analog headroom through the ADC. [Ferrite rod directional pattern](https://www.kc2idf.com/Useful_Goodies/2024/03/13/Radio_Monitoring_A_How_To_Guide.pdf#page=64) · [Receiver blockers and front-end filtering](https://www.analog.com/en/resources/analog-dialogue/articles/2022/05/18/02/02/how-digitally-tunable-filters-enable-wideband-receiver-applications.html)
