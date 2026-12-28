# Fixture-free live ESP32-P4 DRM receiver

This application is isolated from `pcm5102-firmware` and embeds no IQ file.
It uses the official ESP-Hosted topology already present on the board:

```text
ESP32-C6 Wi-Fi coprocessor
  -> ESP-Hosted SDIO remote Wi-Fi interface
  -> ESP32-P4 TCP SpyServer client (192.168.1.53:5555)
  -> SpyServer's supported 192/4 = 48 ksample/s IQ decimation (default)
     or qualified 192/8 = 24 ksample/s IQ decimation (opt-in)
  -> signed-16-bit IQ over Wi-Fi/SDIO
  -> P4 Q15 +5 kHz complex mixer (no redundant second FIR)
  -> 24 or 48 ksample/s S16 IQ ring
  -> Dream DRM demodulator (qualified P4 Q15/SIMD 576=9x64 FFT at
     24 ksample/s or 1,152=9x128 FFT at 48 ksample/s)
  -> core-1 libxaac xHE-AAC decoder
  -> six-second PSRAM PCM ring
  -> PCM5102A, 48 kHz signed-16-bit stereo I2S
```

The IQ ring holds twelve seconds so Dream's initial acquisition burst cannot
back-pressure the TCP stream; the PCM ring holds six seconds. Dream starts
after one second of IQ is buffered and I2S starts after two seconds of PCM are
buffered. SpyServer message sequence gaps, reconnects, IQ queue depth, audio
queue depth, and audio underruns are reported on the serial console.

The stock C6 is driven using Espressif's published P4+C6 performance profile:
4-bit SDIO at 40 MHz, 64 KiB TCP send/receive windows, 64 TCP/IP mailboxes,
AMPDU windows of 32, and Wi-Fi power saving disabled. Dream and the SpyServer
ingress task share core 0 at equal priority: FreeRTOS services pending network
data during long demodulation bursts without permanently putting ingress ahead
of the DSP consumer. TCP and the twelve-second ring absorb acquisition stalls.

## Configuration

Defaults are in `sdkconfig.defaults`:

- Wi-Fi: `home`; set the password in a local defaults file
- SpyServer: `192.168.1.53:5555`
- tuner frequency: 778 kHz
- signal rate: 48 ksample/s by default; the build derives SpyServer stage 2
- Q15 mixer: +5 kHz, moving the DRM carrier to zero IF
- PCM5102: BCK GPIO51, LRCK GPIO31, DIN GPIO30, no MCLK

Use `idf.py menuconfig` or edit the defaults before the first build to change
them. The Wi-Fi password is stored in plaintext in the firmware configuration.

## Build, verify, flash, monitor

From the repository root:

```sh
make build-live-pcm5102
make verify-live-pcm5102
make flash-live-pcm5102 \
  ESP_PORT=/dev/cu.usbmodem5B901831981 ESP_BAUD=921600
make monitor ESP_PORT=/dev/cu.usbmodem5B901831981
```

For the qualified 24 ksample/s SIMD OFDM and PIE/SIMD FEC profile used by the
latest prerecorded benchmark:

```sh
make build-live-pcm5102-24k-simd
make flash-live-pcm5102-24k-simd \
  ESP_PORT=/dev/cu.usbmodem5B901831981 ESP_BAUD=921600
make monitor ESP_PORT=/dev/cu.usbmodem5B901831981
```

Those convenience targets expand to the explicit generic commands:

```sh
make build-live-pcm5102 LIVE_SIGNAL_RATE=24000 \
  LIVE_FIXED_OFDM=1 LIVE_FIXED_FEC=1 LIVE_XHE_ERROR_CONCEALMENT=1 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k-simd
make flash-live-pcm5102 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k-simd \
  ESP_PORT=/dev/cu.usbmodem5B901831981 ESP_BAUD=921600
```

The 115200-baud console accepts frequency changes while streaming:

```text
freq 1278k       # tune a 1278 kHz DRM carrier (applies the +5 kHz IF offset)
tuner 1273k      # set the raw SpyServer IQ center directly
status           # show requested/active center and station frequencies
help
```

Plain Hz and integer `k`/`M` suffixes are accepted. A retune is sent at a
SpyServer message boundary; buffered old audio may play briefly while Dream
loses lock and reacquires the new service.

The live build enables libxaac frame-error concealment. If libxaac still
reports a fatal access-unit error, the adapter logs the raw API error code,
reinitializes the decoder, drops that damaged AU, and continues with the next
one instead of leaving the decoder permanently poisoned.

The dual-core xHE path also keeps completed PCM tails outside its FreeRTOS
result queue and drops work when either bounded audio queue is saturated. This
prevents a full-queue producer/consumer deadlock from orphaning the IQ ring.
`receiver-stack-min-free` is the historical stack high-water mark, not the
current free stack. If the IQ ring is at least 90% full and the decoder makes
no input progress for 30 seconds, the firmware reboots the live pipeline;
SpyServer ingress holds the existing connection during that interval instead
of creating a reconnect storm.

The live profile enables the ESP-DSP ARP4 Q15 FFT and the rev-1.3 four-
butterfly tail repair by default. At initialization the firmware compares the
stock and, when needed, repaired kernel against ANSI using aligned impulse and
deterministic-random vectors. SIMD is enabled only after that qualification
passes. On an unknown silicon revision, or after any numerical failure, the
Q15 OFDM object remains disabled and Dream automatically uses its original
float FFT path.

The SIMD build-time controls are independently tweakable:

```sh
# Original float OFDM FFT, retaining the other P4 SIMD optimizations
make build-live-pcm5102 LIVE_FIXED_OFDM=0

# Try stock ARP4 qualification but forbid the rev-1.3 tail repair. The known
# rev-1.3 board will safely fall back to Dream's float FFT after it fails.
make build-live-pcm5102 LIVE_P4_FFT_REV1_REPAIR=0
```

The clean-signal-qualified lower-rate path is available as an explicit
experimental build knob:

```sh
make build-live-pcm5102 \
  LIVE_SIGNAL_RATE=24000 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k
make flash-live-pcm5102 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k \
  ESP_PORT=/dev/cu.usbmodem5B901831981 ESP_BAUD=921600
```

To receive the 1278 kHz DRM station while retaining the qualified +5 kHz
front-end offset, tune SpyServer 5 kHz below the carrier:

```sh
make build-live-pcm5102 \
  LIVE_SIGNAL_RATE=24000 \
  LIVE_SPYSERVER_FREQUENCY=1273000 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k-1278
make flash-live-pcm5102 \
  LIVE_PCM5102_BUILD_DIR=build/esp32p4-live-pcm5102-24k-1278 \
  ESP_PORT=/dev/cu.usbmodem5B901831981 ESP_BAUD=921600
```

The firmware derives SpyServer decimation stage 3 from 24 ksample/s and rejects
any server-reported rate mismatch before decoding. The prerecorded full-stack
gate produced exact reference PCM and ran 31.6% faster at 24 ksample/s. A
subsequent deterministic 30-second comparison passed added-noise and flat-fade
cases but found a 24 ksample/s regression under moving multipath; see
[ROBUSTNESS_24K.md](../ROBUSTNESS_24K.md). Keep 48 ksample/s as the live default. 12 ksample/s is
not a valid drop-in: Dream converts IQ to a real 6 kHz virtual IF, and a real
12 ksample/s stream cannot contain the full 9 kHz DRM channel.

At 24 ksample/s Dream uses the 576=9x64 Mode-A Q15 transform. Its nine
64-point branches use the same qualified P4 SIMD dispatch and rev-1.3 tail
repair as the 1,152=9x128 48 ksample/s transform. Set `LIVE_FIXED_OFDM=0` to
retain the portable float FFT for comparison.

The expected rev-1.3 startup line is:

```text
dream-fixed: Q15 FFT128 kernel=esp-dsp-arp4-rev1-tail-repair chip-rev=103 selftest-max-error=8 table-align=0 branch-align=0
```

Only the P4 is flashed. The onboard C6 retains its official ESP-Hosted
coprocessor firmware. This board's factory C6 image has been hardware-validated
with the 3.0.6 host driver. If another board reports a Hosted protocol/version
mismatch, use a host component matching that board's factory C6 image rather
than requiring a hard-to-access C6 update.

After a P4 hard reset, SpyServer can retain the abandoned controller TCP socket
until its timeout expires (about one minute in the observed setup). The live
firmware deliberately retries while `control=0`; it will not consume IQ until
it owns tuner control and can guarantee 778 kHz plus decimation stage 2.

## Hardware validation

The repaired-Q15-OFDM profile was exercised end to end on the attached ESP32-P4
rev 1.3 board. Its boot qualification selected
`esp-dsp-arp4-rev1-tail-repair` with an 8-LSB maximum error, Dream acquired the
live service, libxaac opened the 32 kHz xHE-AAC stream, and PCM5102 playback
reached 1,250 blocks with zero underruns. During the same capture, 1,597,440
complex samples arrived in 3,328 SpyServer messages with zero dropped messages;
the IQ queue repeatedly returned to zero.

On the ESP32-P4 rev 1.3 board, the stage-2 build sustained more than 4.9 million
live complex samples with matching input/output counters, zero SpyServer frame
drops, an IQ queue returning to zero, and 4,000 consecutive PCM5102A blocks
with zero underruns. The xHE-AAC worker remained on core 1 in its statically
reserved 112 KiB internal-RAM stack; no decoder stack fell back to PSRAM.
