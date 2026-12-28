# 792 kHz USB IQ SDR bring-up

This is a standalone hardware-validation image. It does not include, replace,
or modify the DRM receiver firmware at runtime.

The Cyclone IV clocks the AD9226 at 30 MHz, preserves all 12 ADC bits, mixes a
runtime-selectable center frequency (power-up default **792 kHz**) to complex
baseband, and CIC5-decimates by
625 to **48,000 complex samples/second**. A selectable 63-tap channel FIR
provides either the original +/-6.5-kHz selective channel or a flat
/-11.2-kHz panorama before signed 16-bit I/Q is sent to
the ESP32-S3 as stereo MSB-justified I2S. The S3 exposes the stream to a PC as
a two-channel USB Audio Class capture device:

```
AD9226 @ 30 MS/s -> 12-bit NCO/mixer @ 792 kHz -> CIC5 /625
       -> 63-tap narrow/panorama FIR -> 48 ksps I/Q -> FPGA I2S (L=I, R=Q)
       -> ESP32-S3 I2S RX DMA -> USB UAC2 -> SDR++ / Quisk
SDR++ Rigctl -> host bridge -> USB CDC -> S3 UART TX -> FPGA NCO
```

Here, `48 ksps IQ` means 48,000 complex samples per second. The USB payload is
192,000 bytes/s (48,000 x two channels x 16 bits), not 48 kbit/s.

## Wiring

This standalone image uses the direct module-header pinout below. Its I2S link
is separate from the older `fpga-ad9226-cyclone4` DFT1 pinout:

| Function | Cyclone IV | ESP32-S3 |
|---|---:|---:|
| I2S BCLK (FPGA -> S3) | PIN_39 | GPIO1 |
| I2S DATA (FPGA -> S3) | PIN_38 | GPIO12 |
| I2S WS/LRCK (FPGA -> S3) | PIN_42 | GPIO2 |
| PLL lock (FPGA -> S3) | PIN_43 | GPIO13 |
| Tuning UART (S3 -> FPGA) | PIN_44 | GPIO14 |
| Ground | FPGA GND | S3 GND |

These are defaults, not buried constants. The S3-side link pins are configurable
under **Dream USB IQ FPGA link** in `idf.py menuconfig`.

The direct AD9226 module header uses the following nonsequential bus order:

| Module signal | FPGA pin | Module signal | FPGA pin |
|---|---:|---|---:|
| D0 | PIN_105 | D1 | PIN_104 |
| D2 | PIN_103 | D3 | PIN_101 |
| D4 | PIN_100 | D5 | PIN_99 |
| D6 | PIN_98 | D7 | PIN_86 |
| D8 | PIN_85 | D9 | PIN_83 |
| D10 | PIN_77 | D11 | PIN_28 |
| CLK | PIN_106 | OTR | PIN_76 |
| GND | PIN_30 input guard | GND | PIN_31 input guard |

PIN_30 and PIN_31 are explicit input-only ground guards in every USB-IQ FPGA
image. Never load an older image that drives these pins after mating this ADC
header. The ADC clock is now on ordinary I/O PIN_106 to match the header; this
is convenient for bring-up but has more clock-route jitter than the dedicated
PLL output previously used on PIN_43. The S3 reset wire is deliberately omitted
and the FPGA uses PLL lock plus the board reset on PIN_88.

It is safe to leave PIN_30 and PIN_31 connected to ground while programming
the current USB-IQ images: Cyclone user I/O is tri-stated with weak pull-ups
during configuration, both signals are fitted as inputs afterward, and every
programming Make target now checks the generated Quartus `.pin` report before
opening the USB-Blaster. This guarantee does not extend to old or unrelated
bitstreams. Never bypass the pin-report gate for this wired ADC header.

The PC must be connected to the S3's **native USB OTG** data port. On a custom
board that is GPIO19/D- and GPIO20/D+. This firmware presents one native-USB
composite device: a persistent CDC console plus the stereo UAC2 microphone.

Power the tested AD9226 module through its screw terminal marked **GND/+5V**.
Its onboard analog circuitry is not correctly powered from 3.3 V. Keep a
common ground among ADC, FPGA, and S3. The FPGA data header must still present
3.3-V-safe logic; never connect the module's +5-V power terminal to an FPGA or
S3 GPIO.

## Two isolation gates

These deliberately exclude the ADC and DDC. Do not continue to live IQ until
both gates produce a clean, uninterrupted 1 kHz tone.

To rebuild and verify every diagnostic artifact in one command:

```sh
make build-usb-iq-sdr-isolation-gates
```

### Gate 1: S3 -> USB -> macOS

This firmware synthesizes signed 16-bit stereo PCM on the S3. It does not
initialize I2S and does not depend on the FPGA:

```sh
make build-usb-iq-sdr-s3-tone
make flash-usb-iq-sdr-s3-tone ESP_PORT=/dev/cu.usbmodemXXXX
```

After reboot, macOS should enumerate **Dream S3 Tone + Console** as an audio
input and create a `/dev/cu.usbmodem*` CDC console. To find its AVFoundation
audio index and monitor it through the Mac speakers:

```sh
ffmpeg -hide_banner -f avfoundation -list_devices true -i dummy
ffplay -nodisp -f avfoundation -i ":AUDIO_INDEX" -af "volume=0.25"
```

Grant the terminal microphone permission if macOS requests it. A clean 1 kHz
tone proves the S3 firmware, TinyUSB UAC endpoint, USB cable, macOS capture,
and speaker-monitor path.

The CDC ready banner identifies `source=S3-TONE` and remains usable while the
UAC2 stream is open. No FPGA wiring is needed for this gate. Its ready-to-flash
image is `esp32s3/build/esp32s3-uac-tone/merged-flash.bin`.

### Gate 2: FPGA -> I2S -> S3 -> USB -> macOS

The diagnostic FPGA image ignores the ADC and continuously sends the same
1 kHz signed stereo PCM at 48 ksps. First build and simulate both sides:

```sh
make verify-usb-iq-sdr-fpga-tone
make build-usb-iq-sdr-fpga-tone-rbf
make build-usb-iq-sdr-s3-fpga-tone
```

Then flash the S3 and program volatile FPGA SRAM:

```sh
make flash-usb-iq-sdr-s3-fpga-tone ESP_PORT=/dev/cu.usbmodemXXXX
make program-usb-iq-sdr-fpga-tone-sram FPGA_PINMAP_APPROVED=YES
```

The SRAM programming recipes intentionally do **not** use openFPGALoader's
`-r`/`--reset` option.  That option resets the Cyclone IV after the load and
therefore discards its newly written volatile configuration.  The symptom is
about 100 ms of valid I2S immediately after every programming operation,
followed by stopped BCLK/WS and a repeating beep at the USB output.

With the USB capture stream open, healthy CDC telemetry is approximately
`WS=48000/s DMA=1000/s bytes=192000 B/s qovf=0`.  Each DMA completion contains
48 stereo frames, so 1,000 DMA completions per second is the expected value.

macOS should enumerate **Dream FPGA I2S Tone + Console**. Monitor it with the
same `ffplay` method. This gate uses FPGA PIN_39/BCLK, PIN_38/DATA, PIN_42/WS and
the S3 GPIO1/BCLK, GPIO12/DATA, GPIO2/WS wiring. The tone FPGA starts without
the S3 reset wire, intentionally removing that extra dependency.

Also connect FPGA PIN_43/PLL-lock to S3 GPIO13 and connect the two boards'
grounds. Both interfaces are 3.3 V. The normal S3 image drives GPIO14 as the
1-Mbaud tuning UART; the tone FPGA safely ignores it. The isolation image
also ignores the board-reset signal on FPGA PIN_88, so this gate depends only on the
50 MHz reference clock and the three I2S wires.

Scope expectations are 1.536 MHz BCLK, 48 kHz WS, and toggling DATA. The FPGA
heartbeat/activity/OK/traffic LEDs should be active and the fault LED off.
The diagnostic image fits in 134 / 6,272 LEs, uses 1,024 memory bits and no
multipliers. Its fully constrained worst-case setup slack is +3.397 ns. The
composite CDC log identifies `source=FPGA-I2S`; the clean audible tone is the
end-to-end runtime verdict. The FPGA image is
`fpga/build/tone-50/usb_i2s_tone_50.rbf`; the S3 image is
`esp32s3/build/esp32s3-fpga-tone/merged-flash.bin`.

Only after both gates sound clean should you restore the normal ADC/DDC FPGA
and S3 firmware. If gate 1 fails, investigate USB/UAC/macOS. If gate 1 passes
but gate 2 fails, the fault is restricted to FPGA clocking, pin wiring, I2S
format, or S3 I2S reception—not the ADC or RF DSP.

## Composite USB diagnostics

The application owns the native USB PHY and exposes CDC ACM and UAC2 in one
TinyUSB configuration. The fixed-function USB Serial/JTAG port used for ROM
download may briefly disappear at application startup; it is replaced by the
composite device, whose CDC port remains present while audio streams. The ROM
USB CDC console and secondary USB Serial/JTAG console are disabled because
they cannot share the PHY with the application TinyUSB device.

Start the reconnecting monitor before reset when diagnosing enumeration:

```sh
make capture-usb-iq-sdr-s3-early
```

The tool follows the disconnect/re-enumeration and succeeds after seeing
`Dream CDC+UAC2 READY`. That banner includes the retained boot count,
reset-reason number, previous stage/error, current source, and sample format.
Periodic source counters continue over CDC, making a valid-but-silent source
distinguishable from a USB enumeration failure. Override the capture glob when
necessary:

```sh
make capture-usb-iq-sdr-s3-early \
  ESP_EARLY_PORT_GLOB='/dev/cu.usbmodem*' ESP_EARLY_TIMEOUT=60
```

Opening the microphone should change `active=0` to `active=1`, settle near
`192000 B/s`, and leave `short=0`. While inactive, I2S DMA continues running;
its discarded descriptors are deliberately not counted as queue overflows.
A growing `short` count means the producer
would overwrite buffered data or could not place a complete 192-byte USB frame
in TinyUSB's FIFO. The FPGA RX DMA descriptor is deliberately the same size as
one USB frame: 48 stereo frames, 192 bytes, and 1 ms at 48 ksps.

## Build and test

From the repository root:

```sh
make verify-usb-iq-sdr-fpga
make build-usb-iq-sdr-fpga
make report-usb-iq-sdr-fpga
make build-usb-iq-sdr-fpga-rbf
make build-usb-iq-sdr-s3
```

For the Airspy-like spectrum/VFO experience, build the separate panorama
image. It powers up centered at 789 kHz and has a CIC-compensated flat passband
through +/-11.2 kHz, so 778--800 kHz is visible in one capture:

```sh
make verify-usb-iq-sdr-fpga-panorama
make build-usb-iq-sdr-fpga-panorama-rbf
make report-usb-iq-sdr-fpga-panorama
make program-usb-iq-sdr-fpga-panorama-sram FPGA_PINMAP_APPROVED=YES
```

After SRAM qualification, persist that exact image with:

```sh
make program-usb-iq-sdr-fpga-panorama-flash FPGA_PINMAP_APPROVED=YES
```

The original `program-usb-iq-sdr-fpga-{sram,flash}` targets remain the narrow
6.5-kHz channel image for maximum adjacent-channel rejection.

The firmware uses TinyUSB's native UAC2 device API; the older Espressif
`usb_device_uac` helper is deliberately not linked. This avoids mixing its
pre-0.20 audio callbacks with the current driver and removes all unused speaker
and feedback-endpoint state. TinyUSB is not taken from the registry's older
`0.19.0~3` package: the current Espressif TinyUSB master is vendored and frozen at commit
`42db982e7c6e8ee7d2f80d15a93a7092d3b708c9`. The component manager may still
show an old package in a stale lockfile, but the build resolves only IDF and
compiles the project component. Provenance and byte-for-byte audit commands
live in `esp32s3/components/tinyusb/UPSTREAM.md`.

The selective full-resolution, runtime-tunable Quartus fit for EP4CE6E22C8
uses 2,833 / 6,272 logic elements (45%), 34,816 / 276,480 memory bits (13%),
and 6 / 30 embedded 9-bit multiplier elements (20%). Worst-case 30 MHz setup
slack is +17.794 ns. The standalone S3 application binary is approximately
242 KiB.

The panorama fit uses 2,856 / 6,272 logic elements (46%), the same 34,816
memory bits and six multiplier elements, and has +18.409 ns worst-case setup
slack at 30 MHz. It therefore costs only 23 LEs over the selective image.

Program volatile FPGA SRAM with USB-Blaster:

```sh
make program-usb-iq-sdr-fpga-sram FPGA_PINMAP_APPROVED=YES
```

After that exact IQ image is qualified in SRAM, persist it in the board's
EPCS4 configuration flash and verify the write:

```sh
make program-usb-iq-sdr-fpga-flash FPGA_PINMAP_APPROVED=YES
```

This flash target deliberately uses `-r`: unlike an SRAM load, the reset is
performed only after flash verification and boots the newly stored image from
EPCS4. Power-cycle afterward to prove autonomous configuration.

Flash the S3 (replace the serial device):

```sh
make flash-usb-iq-sdr-s3 ESP_PORT=/dev/cu.usbmodem11401
```

Program the FPGA first, then reset the S3. Composite CDC statistics should settle near
`192000 B/s` while a PC application has the UAC capture stream open.

## LED meanings

All five board LEDs are active-low:

| LED/pin | Meaning when illuminated |
|---|---|
| LED4 / PIN_1 | slow FPGA heartbeat |
| LED3 / PIN_2 | ADC data changed during the latest status window |
| LED2 / PIN_3 | ADC data is active and no digital fault is latched |
| LED1 / PIN_7 | ADC OTR, DDC overrun, or I2S underrun fault |
| LED0 / PIN_11 | I/Q frames are leaving the FPGA |

`ADC OK` proves clocked digital activity, not analog signal quality or correct
ADC bit ordering. Quisk's spectrum and the 792 kHz AM audio are the stronger
end-to-end checks.

## Quisk

Start Quisk with the supplied focused configuration:

```sh
quisk -c mcu-pilot/usb-iq-sdr/quisk/quisk_conf.py
```

It follows the sound-card I/Q convention from the supplied EasySDR example:
48 kHz stereo capture, channel 0 as I, channel 1 as Q. On macOS, select the
two-input-channel UAC device under **Config -> Sound** if the
`portaudio:Dream USB IQ` substring does not match its displayed name. Select AM and tune
near the center marker; the fixed hardware VFO is 792 kHz and the visible
complex bandwidth is approximately 48 kHz.

If the spectrum is mirrored, swap `channel_i` and `channel_q` in the config.
That is a presentation/polarity correction, not an ADC failure.

## SDR++

The production host interface is the native **Dream Baby SDR** source module.
It couples the composite device's UAC2 IQ samples and CDC tuning interface into
one normal SDR++ hardware source. With the panorama FPGA image, SDR++ keeps the
FPGA at a hardware center and moves its software VFO within the capture before
retuning at an edge, like a conventional SDR. Build, verify, and safely register it:

```sh
make verify-usb-iq-sdr-sdrpp-source
make install-usb-iq-sdr-sdrpp-source
make run-usb-iq-sdr-sdrpp
```

Close SDR++ before the install step. The installer makes a timestamped backup
of `~/.config/sdrpp/config.json`, enables Normal tuning, selects **Dream Baby
SDR**, and initializes the hardware center at 789 kHz. Choose that source and
press Play; 778--800 kHz is then visible simultaneously and can be selected
with the software VFO. No helper process is required. Build details and the uninstall command are in
[`sdrpp-source/README.md`](sdrpp-source/README.md).

For the Pune simulcast, **783 kHz is the DRM channel center** and 792 kHz is
the AM carrier. The DRM channel occupies approximately 778--788 kHz; 778 kHz
is its lower edge, not the receiver tuning center. A healthy on-air DRM signal
therefore appears as a roughly rectangular OFDM block around 783 kHz. Selecting
783 kHz is the correct center-frequency test.

The older generic-Audio diagnostic path remains available. Select **Audio** as
the source, **Dream: microphone** as its two-channel input, and **48 kHz** as
the sample rate. Select SDR++'s **Center** tuning mode, enable **Rigctl Server**
on port 4532, and run:

```sh
make run-usb-iq-sdr-tune-bridge \
  USB_IQ_CDC_PORT=/dev/cu.usbmodemDREAMIQCDC01
```

The legacy bridge asks SDR++ for the selected VFO's absolute frequency and forwards
changes through the composite CDC port. The S3 converts Hz to a 32-bit NCO
phase increment and sends a protected nine-byte UART frame to FPGA PIN_44.
The bridge preserves the working 16-bit UAC2 IQ data plane; it does not carry
IQ itself and adds no sample-stream jitter. If the macOS CDC suffix differs,
use the actual `/dev/cu.usbmodem*` path or omit `USB_IQ_CDC_PORT` for
automatic discovery.

Each Rigctl frequency becomes the FPGA's new zero-IF center. Center tuning
therefore avoids applying the same VFO offset once in hardware and again in
SDR++. Normal tuning double-applies the offset and can make a station vanish.
Never run this bridge alongside the native Dream source; each owns the CDC
device. The bridge owns the CDC device while running, so close `miniterm` first.
For a direct control test without SDR++:

```sh
make tune-usb-iq-sdr USB_IQ_FREQUENCY=778000 \
  USB_IQ_CDC_PORT=/dev/cu.usbmodemDREAMIQCDC01
```

The CDC console also accepts `FREQ 778000`, `F 792000`, `STATUS`,
and `HELP`. Valid tuning is 1 kHz through 14.999 MHz for the first
30-MS/s Nyquist zone. The NCO resolution is approximately 0.006985 Hz. The FPGA
powers up at 792 kHz even if the S3 control wire is disconnected.

The S3 composite-CDC statistics distinguish a valid-but-silent UAC connection
from real samples. With SDR++ running, expect approximately `192000 B/s`, about
96,000 IQ frames per two-second report, a nonzero count close to the frame
count, and nonzero I/Q peaks. It also reports channel RMS, dBFS, and a `clip`
count. A nonzero clip count means the compile-time digital gain is too high;
reduce `DIGITAL_GAIN_BITS` in `ad9226_usb_iq_ep4ce6_50.sv`. The default is 2,
or 12 dB. `FPGA-lock=0`, a zero byte rate, or zero peaks identifies a hardware/
data-plane fault before the SDR++ demodulator. Very small peaks with healthy
transport instead implicate the ADC input level, analog front end, or ADC bit
wiring.

The CIC5 response rejects a 30-kHz input offset by about 32.7 dB before the
channel FIR. The narrow FIR simulation measures approximately -0.06 dB at
5 kHz, -42.9 dB at 8 kHz, and -79.1 dB at 9 kHz. The panorama FIR compensates
the CIC droop to within 0.01 dB through 11.2 kHz and reaches -77.6 dB combined
response at 15 kHz. Neither profile claims a flat 48-kHz analog bandwidth: the
narrow profile favors one DRM/AM service, while panorama guarantees a flat
22.4-kHz inspection span.

## First-power-up checklist

1. Confirm the 50 MHz FPGA oscillator and 30 MHz `adc_clk_out` with a scope.
2. Confirm heartbeat, ADC activity, ADC OK, and IQ-traffic LEDs are on/blinking;
   the fault LED must remain off.
3. Confirm BCLK is about 1.536 MHz, WS is 48 kHz, and DATA toggles.
4. Open the UAC input in Quisk and confirm S3 CDC throughput is ~192,000 B/s.
5. Send `FREQ 792000` over CDC and confirm the telemetry `freq` and
   `tune` counters update.
6. Look for the 792 kHz AM carrier at the center, then listen in AM mode.
