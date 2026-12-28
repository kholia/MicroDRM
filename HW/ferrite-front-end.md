# Medium-wave ferrite antenna and J310 front end

A ferrite loopstick gave good medium-wave reception in prototype testing.
The experimental front end used a common-gate J310-family JFET. The
connections below describe the topology. The prototype winding, coupling
ratio, bias components and supply voltage are still to be recorded.
There are no calibrated sensitivity or bandwidth measurements for this
front end.

```text
Ferrite loopstick → impedance coupling → JFET source (RF in)
                                         JFET gate   (RF ground)
                                         JFET drain  (RF out) → AC coupling → PA3 bias network → PA3
```

| Part of the circuit | Connection and purpose |
| --- | --- |
| Ferrite loopstick | Wind the coil on a ferrite rod and resonate it with a parallel tuning capacitor. Tune the assembled front end, since winding capacitance and the load shift the resonance. Rotate the rod to improve reception or null local interference. Keep it away from MCU clocks and switching supplies. |
| Source input | The common-gate input presents a low RF impedance. A few-turn link winding or a low-turn tap can couple into the source without heavily loading the tuned winding. An input coupling capacitor lets the source bias be set independently of the winding. |
| Gate bias | Keep the gate at RF ground. With the gate at DC ground, a source-to-ground resistor develops the negative gate-to-source bias. Check the actual quiescent current and drain voltage on the assembled stage. |
| Drain output | Feed the drain through its load from a decoupled supply. Take the RF output through a series capacitor so the drain DC level stays separate from the ADC bias. Share the analogue ground with the receiver. |

The SOT-23 [onsemi MMBFJ310LT1G datasheet](https://www.onsemi.com/pdf/datasheet/mmbfj309lt1-d.pdf)
identifies pin 1 as drain, pin 2 as source and pin 3 as gate. Check the
datasheet for the exact ordering code before assigning the footprint.

## Connecting to PA3

The cabled 1 MHz prototype uses a 100 nF coupling capacitor, a 49.9 Ω
termination to the bypassed 1.65 V bias node, and a 33 Ω series resistor
near PA3. Two 2.2 kΩ resistors divide the 3.3 V analogue rail, with
100 nF and 1 µF bypass capacitors from the midpoint to analogue ground.
The 49.9 Ω resistor makes the cabled input a nominal 50 Ω RF load. Check
whether the JFET drain circuit can drive that load. If you change the
termination for an on-board connection, keep a DC return to the ADC
midrail and check the PA3 signal swing and settling.

At the default ADC rate of 444.444 ksample/s, the antenna and any
additional RF filtering must pass both sidebands of the wanted DRM30
channel and reject signals that fold into it. Check the loaded response
across the full occupied channel with the JFET and ADC network attached.

The earlier source-follower LTspice files in the DREAM research repository
(`simulations/schematic/NJ.asc` and `NJ_Complete.asc`) cover a separate
gate-input, source-output experiment. See [Skyworks AN383, Section 8 and
Appendix C](https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/application-notes/AN383.pdf)
for ferrite-loop tuning, loading and placement background.
