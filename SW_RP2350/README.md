# DecDRM on RP2350B

The headless [Adafruit Fruit Jam](#adafruit-fruit-jam), [Core2350B2](#waveshare-core2350b2), and [RP2350-PiZero](#waveshare-rp2350-pizero) receivers use native USB for tuning, diagnostics and audio. Core 0 runs the ADC with DMA, the fixed-point mixer and decimator, USB, and the audio codec. Core 1 runs DecDRM synchronization, OFDM, FAC/SDC/MSC and demultiplexing. The split SBR profile can also run QMF synthesis on Core 1.

The upstream [CasualArclamp DecDRM submodule](https://github.com/CasualArclamp/DecDRM) is pinned to the revision behind the working embedded port. The build extracts its core and applies [the embedded DecDRM patch](receiver/decdrm-embedded.patch) into the build directory. The patch provides the single-precision `no_std` implementation and embedded DSP paths. The [standalone Rust application](receiver/) consumes this core through its receiver API.

The downconverter runs at 24 ksps complex for centered DRM and analog AM, or 48 ksps complex for wide DRM A. At 792 and 1000 kHz the ADC uses the 48 MHz USB PLL at 480 ksps. Other channels can use 384 or nominal 288 ksps to avoid an alias fold. The DMA ring holds 16,384 samples. FIFO, DMA and ring overruns stop capture and trigger a retry. A band-limited front end rejects other frequencies that alias onto the desired channel.

The FFmpeg build uses our mono 4:1 eSBR profile for supported xHE-AAC streams. Other supported configurations use FDK AAC. FFmpeg's writable tables and the larger codec allocations live in PSRAM.

## Build

Use Python 3.12+, GNU Make, CMake, `patch`, the Arm GNU bare-metal toolchain on PATH, and Rust 1.95.0 with the hard-float Cortex-M33 target.

```sh
make setup-rp2350
make
```

The default is the 384 MHz Core2350B2 SBR Lite USB24 image with the 1.30 V core setting and trial QMI timing. The UF2, ELF, map and raw image are in `SW_RP2350/build/`.

## Bring-up

1. Use USB power for bench testing. Feed a low-impedance, band-limited RF signal bias-centered at half the ADC reference to **J3 pin 5 (GPIO42/ADC2)** and connect the source ground to board ground. Begin with a small injected signal and verify its DC bias and swing at the pin with a scope. Keep the waveform between ground and the ADC reference. For an antenna, use a tuned MW preselector and buffer ahead of the ADC. [Waveshare 3.49 schematic](https://files.waveshare.com/wiki/RP2350-Touch-LCD-3.49/RP2350-Touch-LCD-3.49.pdf)
2. Install the UF2 in BOOTSEL mode. The firmware starts in AM at 810 kHz unless a compatible saved frequency is present. Confirm analog reception first. Tune an MW DRM service and select **More → Decoders → DRM A**. Use **DRM HF** for a narrower Mode B/C/D signal.
3. Verify FAC, SDC, and MSC counters and select an audio service. For sustained reception, check the I/Q gap and audio underrun counters and compare the same programme with the FDK-only image. Test an upper-band station with its lower image suppressed at the RF input.

## Adafruit Fruit Jam

Plain `make` from the repository root builds `SW_RP2350/build/fruit-jam-mw-sbr-split-lite-usb24-384-1300mv-qmi-trial.uf2`. This profile uses 24 kHz mono USB audio, a 384 MHz system clock at 1.30 V, and the [QMI timing trial](#384-mhz-memory-timing-trial).

The 288 MHz comparison images use 12 kHz mono USB audio.

```sh
make build-rp2350-fruit-jam
make build-rp2350-fruit-jam-fdk
```

The comparison UF2s are `SW_RP2350/build/fruit-jam-mw.uf2` and `fruit-jam-mw-fdk.uf2`. Connect the board's USB-C port to the host. Hold **Button #1**, press and release **RESET**, then copy the UF2 to the `RP2350` drive. The receiver starts in analog AM at **792 kHz**. Select **Fruit Jam DRM Audio CAT** as a mono recording input and use its USB serial port for [tuning](#usb-cat-commands). The receiver uses the board's fitted 8 MiB PSRAM on GPIO47. [Adafruit pinout and BOOT procedure](https://learn.adafruit.com/adafruit-fruit-jam/pinout), [Pico SDK board definition](https://github.com/raspberrypi/pico-sdk/blob/master/src/boards/include/boards/adafruit_fruit_jam.h)

The Fruit Jam's analog AM USB audio uses peak-tracking gain up to 20 dB with 6 dB of peak headroom. DRM audio is sent at the decoder's PCM level.

For 4:1 mono xHE-AAC, the fast build plays the AAC core through the 12 kHz USB output and skips the extended-band synthesis. On the 1 MHz bench stream each decoded audio frame covers about 85 ms. Compare that with `decode-us` on the debug port when checking whether playback keeps up. `underruns` accumulates until the audio selection changes.

For DRM reception without a software audio decoder, run `make build-rp2350-fruit-jam-no-codec` and flash `fruit-jam-mw-no-codec.uf2`. This build still acquires DRM lock, reports FAC/SDC/MSC and service labels, and plays analog AM over USB. USB audio carries silence while tuned to DRM. The corresponding PiZero target is `make build-rp2350-pizero-no-codec`. Audio-enabled builds report codec errors on the debug port and continue receiving on unsupported configurations or rejected frames.

To test the receiver at the stock 150 MHz CPU clock, run `make build-rp2350-fruit-jam-no-codec RP2350_USB_CLOCK=150` and flash `fruit-jam-mw-no-codec-150.uf2`. Use `RP2350_USB_CLOCK=240` for an intermediate clock and `fruit-jam-mw-no-codec-240.uf2`. The debug port prints the CPU, ADC and PSRAM clocks when opened. Fruit Jam and PiZero keep the ADC clock on the 48 MHz USB PLL from boot for AM and DRM. Both boot AM at 792 kHz and bench DRM at 1 MHz sample at 480 ksps. Other channels can use 384 or nominal 288 ksps to avoid folding near DC or Nyquist. The firmware changes only the conversion divider when a different rate is needed, with ADC conversions and DMA stopped.

On Linux with PulseAudio or PipeWire's PulseAudio server, run `make listen` to play the Fruit Jam through the host's default output. It finds the receiver by name and reuses an existing loopback. Run `make stop-listening` to remove the Fruit Jam loopback.

Run `make record` to save 30 seconds from the Fruit Jam USB microphone to `fruit-jam.wav`. It uses FFmpeg's PulseAudio input and writes 16-bit PCM at the source's advertised sample rate and channel count. Existing files are protected from overwrite.

```sh
make record RECORD_SECONDS=60 RECORD_WAV=drm-1000khz.wav
```

### USB diagnostics

The native USB receiver builds for Fruit Jam, Core2350B2 and PiZero expose two serial ports. Linux usually assigns CAT to `/dev/ttyACM0` and diagnostics to `/dev/ttyACM1`. Start diagnostics in a separate terminal before tuning to DRM.

```sh
make debug | tee fruit-jam-debug.log
```

The logger uses the debug interface's stable Linux USB symlink and reopens it after a disconnect, even if Linux assigns a new `ttyACM` number. Use `python3 SW_RP2350/debug_usb.py --port PATH` to select a specific receiver or port. Leave the board powered during a disconnect so the logger can collect the saved fault report.

The debug port logs ADC and DMA faults, the requested and ready capture generations, I/Q queue progress, DRM frame counts, and codec and USB PCM activity once a second. `timer-backsteps` counts elapsed-time measurements where the end timestamp was earlier than the start. These measurements are discarded so reception can continue. The reconnect header includes the receiver uptime, USB epoch and saved reset registers. A Rust panic or CPU HardFault records the fault and restarts the receiver in AM. A HardFault records the core, PC, LR and fault flags. The `Crash audio stage` line identifies the codec operation active at the fault. The stack scan reports up to four possible return addresses. Use the ELF from the same build to resolve addresses.

If boot stalls before USB initialization or while the host configures USB, the startup watchdog retries at 150 MHz with just the CAT and diagnostic CDC interfaces. The debug header reports `recovery=1` and the `previous-stage` of the failed startup. A power cycle retries normal boot.

If the board still fails to enumerate, enter BOOTSEL and load a USB recovery UF2. This image skips external-memory probing and starts only the two serial interfaces.

```sh
python3 SW_RP2350/build.py --board fruit-jam --usb-recovery
make debug
```

Use `--board core2350b` or `--board pizero` for the corresponding board.

After a DMA ring fault, the debug port separates missed poll deadlines (`late-polls`), unread ring data overwritten by DMA (`full`), and a DMA write address outside the ring (`bad-position`). Each counter accumulates since boot.

```sh
arm-none-eabi-addr2line -a -f -C -i -e SW_RP2350/build/fruit-jam-mw.elf 0xADDRESS
```

For an odd Thumb return address, clear bit 0 and subtract two bytes to look up the caller. Use a fault PC as printed.

The `CPU work` line reports each core's measured work time as a percentage of the previous sample interval. Core 0 accounts for Embassy executor polls, including capture, USB and audio decoding. Core 1 accounts for decoder work outside its event waits. Both use the shared timer. Interrupts that run outside those intervals are omitted. The first reading is `n/a` while the sampler collects its starting values.

The `PSRAM bytes` line reports live usage and the peak since boot. Both include live heap allocations and the static codec tables. `heap-free` is the amount free across the heap. `reserved` is the space outside the heap, including the portion occupied by `tables`. The peak updates on every successful PSRAM allocation, so it includes allocations freed between log lines.

The receiver probes the PSRAM on GPIO47 at boot. Each board's UF2 works with both compatible **2 MiB** and **8 MiB** chips. Check `total=2097152` or `total=8388608` in `make debug` to confirm the detected size. On 2 MiB, the receiver uses 384 I/Q blocks (about one second at 24 ksps), a 48-entry compressed-audio queue and a 1.2-second PCM prebuffer. FFmpeg builds reserve the first 128 KiB for codec tables.

The `Audio` line counts buffer, codec-open and decode failures in `errors` for the current tune. `preplay-errors` counts the subset before producing PCM for USB. `underruns` counts occasions when USB playback ran out of PCM.

For a board comparison, build both audio backends at the same clocks. Use the same station and compare both `CPU work` and `decode-us` after the PCM queue fills.

```sh
make build-rp2350-fruit-jam build-rp2350-fruit-jam-fdk RP2350_USB_CLOCK=240
```

### 48 kHz DRM audio with FFmpeg SBR

```sh
make build-rp2350-fruit-jam-sbr RP2350_USB_CLOCK=240  # fruit-jam-mw-sbr-240.uf2
make build-rp2350-fruit-jam-sbr                    # fruit-jam-mw-sbr.uf2 at 288 MHz
```

Flash the UF2 from `SW_RP2350/build/`. FFmpeg reconstructs the upper audio band from the xHE-AAC spectral band replication data on the board. The receiver sends native 48 kHz mono DRM PCM when the service supplies that rate. Analog AM is interpolated onto the same USB stream. The CAT port and `make listen` work as before.

The QMF synthesis history and filter coefficients use internal SRAM during filtering. If FFmpeg takes more than 95 percent of the corresponding audio duration across eight decoded frames, it first halves the SBR synthesis rate. A 48 kHz service then produces 24 kHz PCM with audio bandwidth up to about 12 kHz. A half-band FIR interpolates that PCM to 48 kHz USB audio. If half-rate synthesis still exceeds the budget, the firmware falls back to the AAC core. The decoder and USB stream stay active through both switches. The debug field `sbr-div` is `1` for full SBR, `2` for half-rate SBR, or `4` for core audio. Retune to start a new full-band trial.

After flashing, run `make listen` and tune to the bench station with `python3 SW_RP2350/cat_drm.py --port /dev/ttyACM0 --khz 1000 --mode b --wait-lock 20`. Allow about 3.2 seconds of decoded audio for prebuffering. For a sustained test, check that `USB-samples` advances at about 48,000 per second and that `underruns` and `unit-drops` stay steady. Continuous full-band playback needs hardware verification. Use `fruit-jam-mw-240.uf2` to compare core-only audio at the same 240 MHz clock.

### Split-core SBR experiment

```sh
make build-rp2350-fruit-jam-sbr-split RP2350_USB_CLOCK=336
```

The resulting `fruit-jam-mw-sbr-split-336.uf2` keeps ADC/DMA capture, the DDC, USB audio, CAT, and the AAC decoder on Core 0. Core 1 runs the DRM RF demodulator, FAC/SDC/MSC decoding and audio access-unit extraction. It checks for FFmpeg's QMF synthesis job between I/Q blocks and before starting demodulation. It accepts jobs when at most 24 I/Q blocks are queued. Core 0's realtime interrupts can run during synthesis. Core 0 renders locally when Core 1 cannot claim the job within 4 ms.

Both cores use the same Cortex-M33 synthesis window. The synthesis and 16-band analysis windows interleave eight scalar accumulators with bulk FPU loads and preserve the original tap order and rounding. The analysis delay line, modulation tables, and temporary synthesis buffers use internal SRAM while each frame is filtered. The split build gives half-rate SBR time to prebuffer. Once playback starts, it falls back to the AAC core if decoding exceeds the budget and the PCM queue drops below half the prebuffer target.

The SBR build also places the USAC spectrum and arithmetic decoder, low-band generator, envelope-energy loop, and 32-point FFT combine in SRAM. The FFmpeg placement attribute marks them for the build to include in the startup SRAM copy. Check the generated ELF with `arm-none-eabi-nm -n` to see the execution addresses in the `0x20000000` SRAM region. The linker enforces the 208 KiB decoder workspace minimum.

Use `make debug` to monitor `qmf-c1` and `qmf-c0`, the cumulative counts of eligible synthesis jobs rendered on each core. `qmf-c1-us` and `qmf-c0-us` report each core's latest synthesis job duration in microseconds. `qmf-claim-us` measures how long the latest Core 1 job waited before it started. Look for a steady PCM queue, zero underruns and drops, and `sbr-div=1` or `2` during playback.

### Reduced-bandwidth SBR experiment

```sh
make build-rp2350-fruit-jam-sbr-lite RP2350_USB_CLOCK=336
```

Flash `fruit-jam-mw-sbr-split-lite-336.uf2`. The receiver starts xHE-AAC at `sbr-div=2` and renders up to 28 QMF bands, about 10.5 kHz in the 24 kHz decoder output. USB audio still runs at 48 kHz. This profile copies the signaled low-to-high subband patches directly and uses the transmitted envelopes, harmonic tones, noise and gain limiter. It omits the whitening predictor and temporal gain smoothing. The PCM-buffer fallback to the AAC core remains available.

On the 78-frame bench fixture, this profile used 20% fewer Cortex-M33 emulator ticks than the regular half-rate build. Filtered RMS from 6.25 to 9.8 kHz was within 0.01 dB of the regular build on that clip. Use `make debug` to check that the PCM queue holds steady at `sbr-div=2` on the board.

The `build-rp2350-fruit-jam-sbr-lite-usb24` target exposes a 24 kHz mono USB capture device. At `sbr-div=2` it queues the decoder PCM directly. AM and the 12 kHz AAC-core fallback are still resampled for the host. Expect about 24,000 `USB-samples` per second and half the previous PCM queue depth in samples for the same buffering time. `make listen` uses the same interface.

### Experimental 336 MHz clock

```sh
make build-rp2350-fruit-jam-psram FRUIT_JAM_PSRAM_CLOCK=336  # fruit-jam-psram-336.uf2
make build-rp2350-fruit-jam-sbr RP2350_USB_CLOCK=336        # fruit-jam-mw-sbr-336.uf2
```

This profile is above the RP2350's rated 150 MHz. It verifies a 1.20 V regulator setting before enabling the 336 MHz system clock, using a 1344 MHz VCO and `/4` output divider. A failed voltage check leaves the board at the stock clock. Flash starts at `/8` during the clock switch. On recognized Puya and Winbond parts, the receiver tests flash reads at 84 MHz and then 67.2 MHz with interleaved PSRAM accesses. It retains the startup timing if neither faster setting passes. The PSRAM window uses `/5` for 67.2 MHz. USB and ADC clocks stay at 48 MHz. [RP2350 datasheet](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf)

Use the PSRAM diagnostic's `a` command to qualify the test board before flashing the receiver. Compare the receiver at 240 and 336 MHz with `make debug` running. The boot header reports the requested and actual clock, regulator setting, QMI clocks and reset information. If the 336 MHz image fails to start, use the Fruit Jam's BOOTSEL procedure to load the 240 MHz UF2.

### Experimental 384 MHz clock and native USB audio

```sh
make build-rp2350-fruit-jam-psram FRUIT_JAM_PSRAM_CLOCK=384       # fruit-jam-psram-384.uf2
make build-rp2350-fruit-jam-sbr-lite RP2350_USB_CLOCK=384        # fruit-jam-mw-sbr-split-lite-384.uf2
make build-rp2350-fruit-jam-sbr-lite-usb24 RP2350_USB_CLOCK=336  # fruit-jam-mw-sbr-split-lite-usb24-336.uf2
make build-rp2350-fruit-jam-sbr-lite-usb24 RP2350_USB_CLOCK=384  # fruit-jam-mw-sbr-split-lite-usb24-384.uf2
```

The experimental profile uses a 1536 MHz VCO and a `/4` divider to reach 384 MHz after the 1.20 V regulator check. The USB, ADC and peripheral clocks use the 48 MHz USB PLL. Flash starts at 38.4 MHz or slower and can qualify at 76.8 or 64 MHz. PSRAM uses 64 MHz. The RP2350 is rated at 150 MHz. [RP2350 datasheet](https://pip-assets.raspberrypi.com/categories/1214-rp2350/documents/RP-008373-DS-4-rp2350-datasheet.pdf)

Run `a` on the 384 MHz PSRAM diagnostic before the 384 MHz receiver. Compare the 336 MHz USB24 image to isolate the audio change and the 384 MHz 48 kHz image to isolate the clock change. Use BOOTSEL to reload a working image if the 384 MHz firmware fails to start.

To try the same 384 MHz profile at 1.30 V, build the separate voltage trial images.

```sh
make build-rp2350-fruit-jam-psram FRUIT_JAM_PSRAM_CLOCK=384 FRUIT_JAM_CORE_MV=1300
make build-rp2350-fruit-jam-sbr-lite-usb24 RP2350_USB_CLOCK=384 FRUIT_JAM_CORE_MV=1300
```

The filenames end in `-384-1300mv.uf2`. The regulator's 1.30 V limit stays enabled. Start with the diagnostic and check for `sys=384 MHz` and `core-mV=1300` before running `a`. The logged voltage is the regulator setting. [RP2350 datasheet, VREG register](https://cdn.sparkfun.com/assets/a/4/6/f/b/rp2350-datasheet.pdf#page=465)

### 384 MHz memory timing trial

```sh
make build-rp2350-fruit-jam-psram FRUIT_JAM_PSRAM_CLOCK=384 FRUIT_JAM_CORE_MV=1300 FRUIT_JAM_QMI_PROFILE=trial
make build-rp2350-fruit-jam-sbr-lite-usb24 RP2350_USB_CLOCK=384 FRUIT_JAM_CORE_MV=1300 FRUIT_JAM_QMI_PROFILE=trial
```

The trial images end in `-384-1300mv-qmi-trial.uf2`. On the Fruit Jam with Winbond flash ID `ef4018` and working PSRAM, the boot probe tests linear-burst PSRAM at 76.8 MHz and flash at 96 MHz. It checks PSRAM reads and writes against the initial timing and tests flash reads interleaved with PSRAM accesses. Failed trials fall back to slower timings. The 76.8 MHz PSRAM setting is below the 84 MHz linear-burst rating. [Adafruit schematic](https://github.com/adafruit/Adafruit-Fruit-Jam-PCB/blob/main/Adafruit%20Fruit%20Jam.sch), [AP Memory PSRAM datasheet](https://www.apmemory.com/wp-content/uploads/APS6404L-3SQR.pdf#page=11), [Winbond flash timing](https://www.alldatasheet.com/html-pdf/1243792/WINBOND/W25Q128JV/22808/65/W25Q128JV.html)

Run `a` on the trial PSRAM diagnostic before using the receiver. If both faster settings qualify, its clock report and the receiver's `make debug` header show 76,800 kHz PSRAM and 96,000 kHz flash. Compare the PCM queue slope with the standard 384 MHz USB24 image.

### RF wiring

Use the pins marked **A2**, **3V** and **GND** on the 2×16 socket header. A2 is GPIO42/ADC2, the input used by the firmware. [Adafruit header diagram](https://github.com/adafruit/Adafruit-Fruit-Jam-PCB/blob/main/Adafruit_Fruit_Jam_PrettyPins.pdf)

| Connection | Fruit Jam header |
| --- | --- |
| Filtered RF through a **10 nF** series capacitor | **A2** |
| Upper **2.2 kΩ** bias resistor | **3V** to **A2** |
| Lower **2.2 kΩ** bias resistor | **A2** to **GND** |
| RF source ground | **GND** |

For a bench check, start with a 792 kHz carrier at about 100 mVpp and verify the signal is centered near 1.65 V at A2.

### PSRAM diagnostic

```sh
make build-rp2350-fruit-jam-psram                         # fruit-jam-psram.uf2 at 150 MHz
make build-rp2350-fruit-jam-psram FRUIT_JAM_PSRAM_CLOCK=288    # fruit-jam-psram-288.uf2
```

Flash the diagnostic in BOOTSEL mode. It replaces the receiver firmware. Open **Fruit Jam PSRAM Diagnostic** on USB serial at 115200 baud and send `a` for the full test and benchmark. See the [diagnostic command list](#psram-test-and-benchmark-uf2).

## Waveshare Core2350B2

Use the **Core2350B2** variant with **8 MiB PSRAM** and the RP-Tiny-Adapter-B USB-C adapter. Connect the 6-pin FFC with the board unpowered, following Waveshare's cable orientation guide. Hold **BOOT** on the adapter, tap **RESET**, then release **BOOT** and copy the UF2 to the `RP2350` drive. [Waveshare board and variant details](https://www.waveshare.com/product/raspberry-pi/core2350b.htm), [Waveshare USB adapter guide](https://www.waveshare.com/wiki/Core2350B0)

| Connection | Core2350B2 header |
| --- | --- |
| Filtered RF through a **10 nF** series capacitor | **P2 pin 4**, GPIO46 / ADC6 |
| Upper **2.2 kΩ** bias resistor | **P2 pin 16** (3V3) to GPIO46 |
| Lower **2.2 kΩ** bias resistor | GPIO46 to board ground |
| RF source ground | Board ground |

Use a low-impedance source and check that the waveform is centered near half the ADC reference and stays between ground and that reference. GPIO47 is wired to PSRAM chip select. [Core2350B schematic](https://files.waveshare.com/wiki/Core2350B0/Core2350B.pdf)

```sh
make build-rp2350-core2350b-psram
make build-rp2350-core2350b-sbr-lite-usb24 RP2350_USB_CLOCK=336
make build-rp2350-core2350b-psram CORE2350B_PSRAM_CLOCK=384 CORE2350B_CORE_MV=1300 CORE2350B_QMI_PROFILE=trial
make build-rp2350-core2350b-sbr-lite-usb24
```

UF2s are in `SW_RP2350/build/`. Run `a` on the stock-clock PSRAM diagnostic and confirm 8 MiB. The 336 MHz receiver is a comparison build for the 384 MHz, 1.30 V memory trial. Both receiver images use split-core SBR Lite, the SRAM codec kernels, and native 24 kHz mono USB audio. Qualify the 384 MHz profile with its matching PSRAM diagnostic before using that receiver image. Both receiver clocks are above the board's 150 MHz rating. [Waveshare Core2350B specifications](https://www.waveshare.com/product/raspberry-pi/core2350b.htm)

On modules with XMC flash ID `204018`, the 384 MHz trial checks 96 MHz flash and 76.8 MHz PSRAM using the same boot probes as on Fruit Jam. The firmware keeps a faster timing only if the corresponding probe passes. Check the actual rates in the `Clocks` line from `make debug`. [XMC flash timing](https://www.xmcwh.com/uploads/801/XM25QH128C_Ver2.1.pdf#page=92)

The receiver boots in AM at 792 kHz. Use `make listen LISTEN_BOARD=core2350b` for audio, the CAT port to tune, and `make debug` to inspect clock and SBR status. With multiple boards attached, pass the Core2350B2 diagnostic symlink to `python3 SW_RP2350/debug_usb.py --port`.

Run `make drm-tune` to tune to 1000 kHz DRM Mode B and stream the diagnostics while the receiver acquires lock. To choose another frequency, run `make drm-tune KHZ=999`, for example. The supported range is 520–1710 kHz. Press Ctrl+C to stop the log. The CAT port defaults to `/dev/ttyACM0` and the debug port is auto-detected. Set `CAT_PORT` and `DEBUG_PORT` to select specific devices.

### Flash over USB while the receiver is running

On Linux, run `make flash` from the repository root after building the receiver. It uses `/dev/ttyACM0` and waits for the drive to mount at `/run/media/<your-login>/RP2350`. If the drive is already mounted there, it copies the UF2 directly. Set `CAT_PORT`, `RP2350_MOUNT`, or `RP2350_UF2` to use a different port, mount point, or image. Relative paths are resolved from the repository root.

Set the receiver's CAT serial port to 1200 baud to enter BOOTSEL. Use the corresponding `/dev/serial/by-id/` path when several USB serial devices are attached.

```sh
stty -F /dev/ttyACM0 1200
```

The Python CAT tool also supports this with `pyserial`.

```sh
python3 SW_RP2350/cat_drm.py --port /dev/ttyACM0 --bootsel
```

Copy the new UF2 to the `RP2350` drive. If the installed firmware lacks a compatible CAT port, use the adapter's **BOOT** and **RESET** buttons for the initial load or recovery.

## Waveshare RP2350-PiZero

```sh
make build-rp2350-pizero
```

The build writes `SW_RP2350/build/pizero-mw.uf2`. Use `make build-rp2350-pizero-fdk` for `pizero-mw-fdk.uf2`. Hold **BOOT** while connecting **J4 native USB-C**, then copy the UF2 to the `RP2350` drive. After reboot, select **PiZero DRM Audio CAT** as a USB audio input for 12 kHz mono audio. Open its USB CDC serial port for [tuning](#usb-cat-commands). [Waveshare boot instructions](https://www.waveshare.com/wiki/RP2350-PiZero)

The PiZero firmware starts in analog AM at 792 kHz. At boot, `FA;` returns `FA00000792000;`. For DRM decoding, fit compatible **2 MiB** or **8 MiB** PSRAM on the expansion pads with CS on GPIO47. [PiZero board specifications](https://www.waveshare.com/wiki/RP2350-PiZero)

### RF wiring

The PiZero routes **GPIO42 / ADC2 to the microSD socket’s DAT2 contact**, with no ADC input on the 40-pin header. Use a microSD breakout adapter in place of the card. The pin numbers below are physical connector positions. [PiZero schematic](https://files.waveshare.com/wiki/RP2350-PiZero/RP2350-PiZero.pdf)

| Connection | PiZero pin |
| --- | --- |
| Filtered RF through a **10 nF** series capacitor | **J1 microSD contact 1 (DAT2)** |
| RF ground and lower **2.2 kΩ** bias resistor | **40-pin header pin 39 (GND)** |
| Upper **2.2 kΩ** bias resistor | **40-pin header pin 17 (3V3)** |
| Bench power | **J4 native USB-C** |

Join both bias resistors to DAT2. Start with a 792 kHz test carrier at about **100 mVpp at DAT2**, centered near **1.65 V**. Verify the waveform with a scope and keep it within the ADC’s ground-to-reference range. DAT2 is dedicated to RF in this hookup. [RP2350 ADC specifications](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf)

### PSRAM test and benchmark UF2

```sh
make build-rp2350-pizero-psram                         # pizero-psram.uf2 at 150 MHz
make build-rp2350-pizero-psram PIZERO_PSRAM_CLOCK=288    # pizero-psram-288.uf2
```

Flash the diagnostic UF2 from `SW_RP2350/build/` over J4 in BOOTSEL mode. This replaces the receiver firmware. Open **PiZero PSRAM Diagnostic** on USB CDC at 115200 baud and send one character.

| Key | Result |
| --- | --- |
| `i` | Read the PSRAM ID, detected size, QMI clock and probe diagnostics |
| `t` | Test the full detected capacity with walking bits, checkerboards and address patterns. Failures report the first bad byte offset and the mismatch count |
| `b` | Measure uncached CPU read/write throughput in MiB/s and dependent read latency in ns/access, using a 1 MiB window |
| `a` | Test, then benchmark if the test passes |
| `?` | Show the command list |

The test and benchmark overwrite PSRAM contents. The 150 MHz image checks the board at its rated system clock. The 288 MHz image exercises the receiver's clock and QMI configuration. The tester uses the same GPIO47 PSRAM probe and flash-bus checks as the receiver. [Receiver PSRAM probe](receiver/src/memory.rs), [Raspberry Pi SDK PSRAM driver](https://github.com/raspberrypi/pico-sdk/blob/master/src/rp2_common/hardware_psram/psram.c), [PiZero schematic](https://files.waveshare.com/wiki/RP2350-PiZero/RP2350-PiZero.pdf)

## USB CAT commands

The first CDC interface is SimpleCAT at 115200 baud. On Linux it typically appears as `/dev/ttyACM0`. Send a carriage return after each command and read a CRLF-terminated reply. The second CDC interface carries diagnostics for `make debug`. The receivers boot in AM at 792 kHz. [Hamlib SimpleCAT backend](https://github.com/Hamlib/Hamlib/blob/master/rigs/simplecat/simplecat.c)

| Command | Reply or action |
| --- | --- |
| `FREQ` | `FREQ 792000` at boot |
| `FREQ 810000` | Tune to 810 kHz in the current mode and reply `OK` |
| `MODE` | `MODE AM` for the Hamlib-compatible receiver mode |
| `MODE AM` | Select analog AM and reply `OK` |
| `PTT`, `TX OFF` | Reply `PTT OFF` or `OK`, respectively |
| `VERSION` | Read the MicroDRM firmware version |
| `DRM B 1000000` | Tune to 1000 kHz with the centered DRM profile and reply `OK` |
| `DRM A 810000` | Tune to 810 kHz with the wide DRM profile and reply `OK` |
| `DRM` | Read profile, frequency, lock and service label, or `DRM OFF` |
| `DRM OFF` | Return to analog AM at the current frequency |
| `STATS`, `ADC` | Read the DRM and ADC diagnostic counters in hex |

The receiver rejects unsupported commands with `ERR`. Use a Hamlib release that lists model 41001 as **Simple CAT**.

```sh
rigctl -m 41001 -r /dev/ttyACM0 -s 115200 f F 1000000 f m
python3 SW_RP2350/cat_drm.py --khz 1000 --mode b --wait-lock 15
```

`cat_drm.py` defaults to `/dev/ttyACM0` and accepts `--port` for a different device. If the tune acknowledgement times out, the script checks the receiver's current mode and frequency. It prints capture and decoder counters on a lock timeout. The receiver stays tuned after the script exits.

## Host checks

```sh
python3 SW_RP2350/build.py --stage-only
cargo +1.95.0 test --locked --release \
  --manifest-path SW_RP2350/receiver/Cargo.toml \
  --test rf -- --nocapture

mkdir -p SW_RP2350/build
python3 SW_RP2350/generate_tables.py > SW_RP2350/build/mw_tables.rs
OUT_DIR="$PWD/SW_RP2350/build" rustc +1.95.0 --edition 2024 -O --test \
  SW_RP2350/test_ddc.rs -o SW_RP2350/build/test-ddc
SW_RP2350/build/test-ddc
```

The synthetic DRM30 tests pass quantized real RF through the DDC and a portable reference for the firmware's half-band filter before decoding. They check FAC, SDC and MSC recovery for Mode A at 810 and 1701 kHz and Mode B at 1000 kHz with the HackRF bench profile's channel settings. Physical ADC performance and real-time xHE-AAC playback are bench checks.
