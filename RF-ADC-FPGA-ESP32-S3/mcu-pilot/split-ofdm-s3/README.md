# ESP32-S3 split DRM receiver

This standalone project supports the autonomous production split and the
earlier host-assisted development split. It does not alter the existing P4 or
native-IQ S3 live firmwares.

The autonomous AG16KL144A path is:

```text
MS9280 10-bit ADC at 30.72 MS/s
  -> FPGA 778 kHz NCO/mixer + 24 ksps CIC/half-band decimation
  -> Dream-matched analytic IQ + Mode-A CP acquisition + Q15 FFT
  -> SPI DFT1, 205 complex carriers/symbol with CRC-16
  -> ESP32-S3 pilot/frame sync + channel estimation/equalization
  -> cell demap + FAC/SDC/MSC FEC + xHE-AAC -> PCM5102A
```

This boundary deliberately leaves the robust, adaptive channel estimator on
the S3. It avoids baking a clean-channel-only approximation into FPGA while
removing the high-rate ADC, DDC, acquisition and FFT load from the MCU. The
physical format is documented in
[`FPGA_DFT1_PROTOCOL.md`](FPGA_DFT1_PROTOCOL.md).

The default split is after channel estimation and equalization:

```text
SpyServer -> 24 ksps IQ -> P4-matched +5 kHz mixer/gain
          -> host frequency/time/pilot sync + FFT + channel estimation/equalization
          -> TCP, framed F32 equalized cells + channel reliability
          -> ESP32-S3 cell demap + FAC/SDC/MSC + deinterleaver/FEC
          -> xHE-AAC -> PCM5102A
```

For Mode A this transports roughly 205 cells x 12 bytes x 37.5 symbols/s, or
about 92 kB/s plus small headers. That is comparable to the 96 kB/s raw-IQ
stream, but removes the S3's single largest remaining DSP stage instead of
merely reducing network bandwidth. TCP gives ordered delivery and backpressure;
each frame has a sequence number and separate header/payload CRC-32 checks. The
S3 still owns cell mapping, all FAC/SDC/MSC error correction and service
decoding, xHE-AAC, and audio output.

The old post-FFT Q15 transport remains available as a build-time compatibility
profile (`CONFIG_DREAM_SPLIT_EQUALIZED=n`) and host runtime selection
(`DREAM_SPLIT_STAGE=ofdm`). The default firmware selects equalized cells.
Normal P4/S3 IQ builds do not enable either host tap and remain undisturbed.

The production physical source disables Wi-Fi/TCP and receives FPGA-master
SPI mode-0 `DFT1` frames on CLK=GPIO41, DATA=GPIO42 and CS=GPIO9. Malformed
frames are discarded without repeatedly destroying the xHE decoder; sequence
gaps are counted and reported. The older `DEQ1` equalized-cell endpoint remains
as an experimental compile profile, documented in
[`FPGA_DEQ1_PROTOCOL.md`](FPGA_DEQ1_PROTOCOL.md), but is not the shipped RBF.

The saved-IQ acceptance gate runs the autonomous Verilog frontend and the same
downstream MCU decoder stack. It currently produces 768,000 PCM samples with
exact Dream-reference FNV-1a hash `9c098605f237a5cb`:

```sh
make verilator-fpga-mode-a-fft-pcm
make verilator-fpga-mode-a-fft-spi
```

The finite end-to-end host gate replays the qualified IQ capture through the
host DSP, serializes and CRC-checks the exact wire format, then feeds it to the
same external-equalized API linked into the S3 firmware:

```sh
make qualify-split-ofdm
```

The strict portable-FDK reference delivers 600 joined-RTL equalized-cell frames
and decodes 844,800 PCM samples with exact host/P4 hash
`3c9faeef3836766f`. The earlier optimized-host FDK run used a different
architecture arithmetic profile and produced `349234c2f442f333`; it is not the
cross-target acceptance value. The earlier libxaac boundary test produced the same
PCM hash (`a1ab4abab775cc8b`) from equalized and legacy post-FFT transports,
proving both split boundaries are bit-identical downstream. PCM hashes are not
expected to match across two independent xHE-AAC implementations.

## Build and flash the S3

Defaults target an ESP32-S3 N8R8 (8 MiB flash, 8 MiB octal PSRAM), native Wi-Fi
SSID `home`, and PCM5102 pins BCK=GPIO1, LRCK/WS=GPIO2, DIN=GPIO12. MCLK is
disabled.

```sh
make fetch-fdk-aac
make build-split-ofdm-s3
make verify-split-ofdm-s3
make flash-split-ofdm-s3 ESP_PORT=/dev/cu.usbmodemXXXX
make monitor ESP_PORT=/dev/cu.usbmodemXXXX
```

The default xHE-AAC backend is the current upstream `fdk-aac` receiver. It is
a fixed-point decoder with native DRM/USAC support; only its decoder-side
modules are built. Fetch the exact tested upstream revision once after a clean
checkout; it is placed under ignored `mcu-pilot/third_party` source storage:

```sh
./mcu-pilot/tools/fetch_fdk_aac.sh
```

The fetcher pins commit `7c83d08002332b2730c845eec3497e6bf585dd28`
(verified against upstream on 2026-09-02) and refuses to overwrite a different
or modified checkout. A source tree can instead be selected with
`FDK_AAC_DIR=/path/to/fdk-aac`; the original pilot's `./fdk-aac` location is a
final developer fallback. For a controlled A/B comparison, the previous
decoder remains available without source edits:

```sh
SPLIT_XHE_CODEC=libxaac make build-split-ofdm-s3 \
  SPLIT_S3_BUILD_DIR=build/esp32s3-split-ofdm-libxaac
```

Do not substitute the `arduino-fdk-aac` wrapper for this build. The copy
evaluated here is based on older FDK 2.0.1 sources and explicitly removes all
architecture assembly. The upstream `fdk-aac` checkout is newer (2.0.3),
supports `AOT_DRM_USAC`/`TT_DRM`, and is the more credible optimization base.
FDK's source license and codec-patent terms must be reviewed before a
commercial product ships; this selection is for the receiver pilot.

Watch the serial log for `Wi-Fi ready: 192.168.1.x` and `waiting for host OFDM
stream on TCP port 7373`.

## Build and flash the Cyclone-IV/JTAG S3 receiver

This is the correct S3 image for the EP4CE6E22 + AD9226 frontend. It does not
embed an FPGA image and does not run the AGM passive-serial loader: program the
Cyclone IV independently through its USB-Blaster/JTAG port. The physical DFT1
link and control wiring is:

| ESP32-S3 | Cyclone-IV signal | FPGA package pin |
|---|---|---:|
| GPIO13 | `s3_dclk` | 30 (J4-15) |
| GPIO14 | `s3_data` | 31 (J4-16) |
| GPIO11 | `s3_cs_n` | 32 (J4-17) |
| GPIO9 | `clock_locked` | 33 (J4-18) |
| GPIO10 | `s3_reset_n` (open drain) | 34 (J4-19) |
| GND | GND | J4-23/24 |

PCM5102 remains BCK=GPIO1, LRCK/WS=GPIO2 and DIN=GPIO12. All FPGA/S3 signals
are 3.3-V logic. The FPGA QSF enables a weak pull-up on `s3_reset_n`; the S3
also releases GPIO10 as an open-drain high after it observes PLL lock on GPIO9.

Build and validate the pin-locked firmware:

```sh
make fetch-fdk-aac
make build-split-ofdm-s3-cyclone4-jtag
make verify-split-ofdm-s3-cyclone4-jtag
```

Program the FPGA first, then flash and monitor the S3:

```sh
make program-fpga-ad9226-ep4ce6-50-sram FPGA_PINMAP_APPROVED=YES

make flash-split-ofdm-s3-cyclone4-jtag \
  ESP_PORT=/dev/cu.usbmodemXXXX
make monitor ESP_PORT=/dev/cu.usbmodemXXXX
```

The S3 startup is fail-closed: it asserts GPIO10, waits up to two seconds for
GPIO9 to report PLL lock, releases reset, and only then enables the SPI slave
and decoder. Expected log lines include `JTAG-configured FPGA ready`, `FPGA
DFT1 source ready: CLK=GPIO13 DATA=GPIO14 CS=GPIO11`, and `PCM5102A ready`.
Because this image contains no IQ fixture, Wi-Fi stack, or FPGA bitstream, it
cannot accidentally enter the older TCP or AGM boot paths.

## Configure an AG16KL144A from the S3 at boot

The autonomous boot target embeds Supra's passive-serial production Mode-A
image, `ms9280_mode_a_fft_ag16k_slave.rbf`, and configures the FPGA before
allocating the decoder. It then releases the shared pins and starts the
physical DFT1 receiver. The normal host-assisted split build does not include
the image or claim the pins.

Wire five S3 GPIOs to the AG16K passive-serial configuration interface. Route
one additional chip-select for the future user-mode equalized-cell transport:

| ESP32-S3 | AG16KL144A | Direction | Board requirement |
|---|---|---:|---|
| GPIO38 | `nCONFIG` | S3 -> FPGA | external pull-up required |
| GPIO39 | `nSTATUS` | FPGA -> S3 | external pull-up required |
| GPIO40 | `CONF_DONE` | FPGA -> S3 | external pull-up required |
| GPIO41 | `DCLK` | S3 -> FPGA, then FPGA -> S3 | hardware-SPI clock |
| GPIO42 | `DATA0` | S3 -> FPGA, then FPGA -> S3 | hardware-SPI data |
| GPIO9 | user `CS_N` | FPGA -> S3 | `DFT1` frame select; unused during configuration |
| GND | GND | -- | common ground |

Strap `MSEL[2:0] = 000` for passive-serial mode. **The 2026-09-04 HardwareRX
schematic export still connects MSEL2 and MSEL0 to 3V3 and MSEL1 to ground
(`101`, active serial); change both high straps to ground before using this
loader.** AGM's [AG10K/AG16K design guide](https://www.agmcn.com/news/7328.html)
documents `010`/`101` for active serial and `000` for passive serial. Use I/O-
bank voltages that are electrically compatible with the S3; the current design
assumes 3.3-V logic. Do not share these driven signals with an active
configuration flash or programming cable without proper isolation. The mapped
GPIOs do not conflict with PCM5102 BCK=1, LRCK=2 and DIN=12.

The Makefile defaults now match the updated HardwareRX schematic. Build and
flash with:

```sh
make build-split-ofdm-s3-agm-boot

make flash-split-ofdm-s3-agm-boot \
  ESP_PORT=/dev/cu.usbmodemXXXX
```

Override `AGM_FPGA_*_GPIO` on the make command only for another board revision.

`AGM_FPGA_CLOCK_HZ=2000000` is the conservative default and may be set from
100 kHz through 10 MHz for board characterization. The loader sends each RBF
byte LSB-first using SPI mode 0, continuously checks `nSTATUS`, waits for
`CONF_DONE`, adds 64 user-mode startup clocks, and verifies both status pins.
The RBF byte count and SHA-256 are computed at configure time and printed at
boot. Any reset acknowledgement, transfer, or completion failure leaves
`nCONFIG` low and prevents receiver startup.

`DCLK` and `DATA0` are deliberately reused after configuration as FPGA-to-S3
transport outputs. The loader releases both S3 GPIOs to high impedance after
freeing its SPI master. The FPGA wrapper independently keeps both pins high
impedance for just over 1 ms after entering user mode, then enables its 7.68 MHz
DFT1 transport. This two-sided handoff prevents configuration/user-I/O bus
contention; do not remove either side of it.

This follows the same fail-closed, hash-bound artifact discipline used by the
local AGaMEMnon project. AGaMEMnon's actual loader cannot be copied directly:
it programs an AG32/AGRV2K fabric through the device's internal FCB registers,
whereas this standalone AG16K uses external passive serial.

### FPGA readiness boundary

The integrated RBF contains the ten-bit MS9280 capture, 778 kHz NCO/mixer,
CIC/half-band decimation, Dream-compatible analytic projection, Mode-A cyclic-
prefix acquisition, continuous 576-point Q15 FFT and CRC-protected DFT1 link.
The matching S3 image embeds that exact RBF and links the physical DFT1 parser.
The saved recording proves exact downstream PCM parity across this boundary.

This is a strong pilot, not yet a general-purpose DRM1000 replacement. The
current FPGA frontend is fixed to 778 kHz, robustness Mode A and 10 kHz
occupancy 2. Real-board ADC timing, analog level/OTR behavior, long-duration
SPI continuity and live audio must still be qualified. Modes B/C/D, alternate
occupancies, retuning and the fading/multipath suite are explicit follow-on
work. Channel estimation remains on the S3 so Dream's robust adaptive method
is preserved rather than replaced by an unqualified FPGA shortcut.

The split profile deliberately disables the unused MCU frequency/time/FFT and
channel-estimation kernels. `CONFIG_DSP_OPTIMIZED`, the 240 MHz performance
profile and finite-only fast-math transforms are enabled for the remaining FEC
code. The portable fixed-u16 Viterbi remains available for experiments, but is
not the production S3 default: it is bit-exact on the qualification capture and
roughly twice as slow as the optimized float decoder on this chip. Fast math is
a safe, tweakable build switch:

```sh
DREAM_ESP32_FAST_MATH=0 make build-split-ofdm-s3
```

The host owns the FFT and channel estimator at this split boundary, so their S3
kernels are not linked into the active path. They remain used and qualified in
the standalone S3 IQ firmware.

The specialized host binary disables its interactive terminal display. Dream's
console normally opens `/dev/tty` directly, bypassing stdout/stderr redirection,
and its multi-line redraw can throttle an unattended live sender. Ordinary host
diagnostics are also sent to `/dev/null` by default; set
`DREAM_SPLIT_HOST_LOG=/path/to/frontend.log` to retain them for a diagnostic
run. The host continues its full receive path for acquisition parity, while
the S3 independently owns the authoritative SDC/MSC/audio result.

Decoded audio crosses a 384,000-byte (2 s) PSRAM stream buffer and begins after
a 288,000-byte (1.5 s) prefill. The mostly blocked DMA feeder now runs on core 0,
which has substantial margin after host equalization. xHE-AAC alone owns core 1,
with an eight-job/eight-result pipeline and a 114,688-byte static internal-RAM
stack. The DMA feeder has priority 20 and the xHE worker has priority 19, so
audio production outranks background work while an imminent DMA write can
still preempt it. The xHE priority is deliberately tweakable:

```sh
DREAM_ESP32_AUDIO_TASK_PRIORITY=18 make build-split-ofdm-s3
```

The worker yields once per four access units rather than once per access unit.
The worker is started lazily by the first real audio superframe, so transient
SDC modes do not create and destroy zero-job tasks during acquisition. The lazy
Journaline cache is capped at 128 KiB.

The asynchronous drain exposes only complete 38,400-sample (400 ms stereo)
blocks to Dream's cyclic sound buffer. This matters with FDK: three decoded
4096-sample/32-kHz access units resample to 36,864 stereo samples, and exposing
that partial block used to wrap the transfer buffer before the 400 ms writer
threshold was ever reached. The I2S device is opened before Wi-Fi/decoder
acquisition so its DMA-only internal-memory reservation cannot be starved by
FDK's small hot allocations; playback still waits for the configured prefill.

Live worker telemetry separates `avg-codec-us` (only codec `Decode()` calls)
from `avg-post-yield-us` (32-to-48 kHz resampling, concealment/reverb, PCM
packing, allocation and scheduler preemption). `queued=8/8` together with
`dropped jobs` proves that core 1 is not servicing audio superframes fast
enough; `audio ... queued=0` proves producer starvation rather than an I2S/DMA
sink bottleneck. The final profile similarly keeps `audio-worker`, `xhe-codec`,
`audio-post`, and the core-0 `audio-module` bookkeeping separate.

With FDK selected, `dream-fdk` additionally reports every 32 access units and
separates input fill, the actual `aacDecoder_DecodeFrame()` call, and Dream's
fixed-PCM-to-float copy. This distinguishes a codec-kernel bottleneck from
resampling/PCM packing or scheduler delay without perturbing every frame with
logging.

### Allocation policy

The decoded PCM runway is linker-placed in external-RAM BSS, not obtained from
the heap:

| Region | Placement | Reserved bytes | Reason |
|---|---:|---:|---|
| decoded PCM stream runway | PSRAM | 384,000 | Large, sequential, DMA feeder decoupling |

FDK owns and sizes its fixed-point decoder state dynamically, so the FDK build
does not reserve libxaac's 3,735,552-byte arena. This both makes the true memory
cost observable and avoids paying for two decoder working sets. The legacy
libxaac comparison build retains the measured arena and can change its
reservation without editing source:

```sh
DREAM_XHE_STATIC_ARENA_BYTES=3768320 make build-split-ofdm-s3
```

The 24 KiB equalized-cell array is a 16-byte-aligned static PSRAM object. The
4 KiB PCM staging block, receiver/PCM/xHE task stacks, task control blocks, and
both audio queue control/storage regions are static internal-RAM objects with
at least 16-byte alignment. The legacy Q15 receiver now correctly converts its
big-endian wire samples in place after CRC validation; the prior host-only
qualification had masked this hardware-path byte-order bug. Remaining
variable-sized Dream vectors use a two-tier allocator: objects
up to 4 KiB prefer internal RAM only while a 96 KiB low-water reserve remains;
large or cold objects go to PSRAM. These knobs are also build-time adjustable:

```sh
DREAM_ESP32_INTERNAL_ALLOC_MAX=2048 \
DREAM_ESP32_INTERNAL_ALLOC_RESERVE=114688 \
  make build-split-ofdm-s3
```

This is intentionally not a worst-case static pool for every C++ vector. Audio
superframe/result sizes depend on the transmitted service, and pinning eight
maximum-size results would permanently consume roughly 600 KiB even while the
queues are empty. Those bounded but variable buffers remain heap-backed; the
multi-megabyte allocation whose contiguity mattered is now isolated.

The libxaac boot log reports the arena base/capacity and every successful open
reports arena high-water plus free/largest heap PSRAM. The FDK build instead
reports that no libxaac arena is reserved and includes remaining PSRAM in its
periodic decoder profile. The build verifier checks that exactly the selected
decoder's entry points are linked into the application image.

## Build and run the host half

```sh
make build-split-ofdm-host

make run-split-ofdm-live SPLIT_S3_IP=192.168.1.42 \
  SPYSERVER_HOST=192.168.1.53 SPYSERVER_PORT=5555 \
  LIVE_SPYSERVER_FREQUENCY=778000
```

When the 778/792 kHz PNQ AIR simulcast is off-air, exercise the same
host-equalized TCP, S3 FEC/xHE-AAC, and PCM5102 path with the checked-in known-
good 778 kHz recording. Keep the serial monitor running in another terminal:

```sh
make build-split-ofdm-host
make monitor ESP_PORT=/dev/cu.usbmodem11401
make replay-split-ofdm-hw SPLIT_S3_IP=192.168.1.57
```

The helper first runs the complete host DSP against the IQ recording and
captures its CRC-protected wire frames. It then opens a fresh connection and
paces those frames at the DRM mode's over-the-air symbol rate. This keeps host
acquisition latency and file-loop timing out of the MCU deadline measurement.
`DREAM_SPLIT_HOST_LOG=/tmp/host.log` retains otherwise-suppressed host
diagnostics; `SPLIT_REPLAY_CAPTURE_SECONDS=20` controls the finite frontend
capture interval.

Replace `192.168.1.42` with the address printed by the S3. The host requests
the qualified 24 ksps SpyServer stream, applies the same +5 kHz complex mixer
and Q15 gain shift used by the working P4 firmware, uses Dream channel 6 for
the resulting zero-IF analytic input, performs acquisition, the 576-point
Mode-A FFT, pilot synchronization, and channel estimation/equalization, then
sends equalized cells plus channel reliability. The mixer defaults are
`DREAM_FRONTEND_OFFSET_HZ=5000` and `DREAM_FRONTEND_GAIN_SHIFT=4`; both can be
overridden on the `make run-split-ofdm-live` command line for diagnosis.

For the Airspy HF+ Discovery, the launcher matches the proven P4 defaults:
hardware gain index 8, zero SpyServer digital gain, and a saturating ×16 gain
in the frequency shifter. Override these independently with
`SPYSERVER_GAIN=<hardware-gain>`, `SPYSERVER_DIGITAL_GAIN=<dB>`, and
`DREAM_FRONTEND_GAIN_SHIFT=<0..8>`. Set `SPYSERVER_GAIN=` explicitly empty to
preserve a gain owned by another SpyServer controller. Dream's
console `IF Level` is an uncalibrated dBFS peak (`20*log10(peak/32767)`), not
antenna strength or SNR. If SDR++ is also connected, it may own SpyServer's RF
gain and centre-frequency controls; this launcher can attach passively as long
as 778 kHz remains inside the advertised IQ tuning range.

The shifter prints ten-second peak and saturation counters. A nonzero
`saturated=` count means the combined SpyServer digital gain and frontend shift
are too aggressive; reduce `SPYSERVER_DIGITAL_GAIN` first. This telemetry is
more actionable than the console IF-level number.

## Measured CPU effect

The first split removed input/resample/frequency-sync/time-sync/FFT. This
revision additionally removes channel estimation, which had consumed about
40% of the S3 receiver-core time. Hardware now measures roughly 10--14 ms per
Mode-A symbol on core 0, comfortably inside the 26.67 ms deadline. In the
90-second live run, demap/FAC/SDC/MSC averaged 10.14 ms/symbol; Viterbi was the
largest measured substage at 16.44 ms per FEC invocation, not per OFDM symbol.

On the attached 240 MHz ESP32-S3, the original playback-active split receiver
averaged about 28.3 ms per Mode-A symbol against a 26.67 ms real-time budget.
Fast math, disabled Wi-Fi power saving, asynchronous PCM, and moving the I2S
feeder off the receiver core brought a controlled 773-symbol run to about
26.17 ms/symbol. A longer audio-producing run subsequently reached 27.06
ms/symbol and saturated the xHE job queue. Host equalization fixes the
receiver-core deadline and lets the PCM feeder vacate core 1, but it cannot
make an xHE-AAC implementation execute faster.

The FDK A/B result is decisive. Libxaac needed roughly 615 ms of codec time and
725 ms total per three-AU job, filled the 8/8 queue, and dropped jobs. Upstream
fixed-point FDK settles around 152 ms of codec time and 252 ms total per job:
about 4.0x faster in the codec and 2.9x faster end-to-end in the extended run.
Shorter runs measured 114--141 ms per codec job, a 4.4--5.4x codec speedup.
The roughly 400 ms job arrival interval leaves useful real-time margin, and the
live run completed 215/215 jobs with zero dropped jobs or results.

Inside FDK, input fill averaged 80 us per AU, fixed-PCM-to-float copy 2.4 ms,
and `aacDecoder_DecodeFrame()` 46.1 ms. Decoder kernels therefore remain the
right target for a future Xtensa/AES3 optimization, but are no longer blocking
real-time playback. The DMA-first, one-second-prefill diagnostic run reached
4,000 output blocks. It had one isolated burst of 11 underrun blocks after a
temporary runway dip, then accumulated no further underruns. The production
default now spends no additional RAM but waits for a 1.5 s prefill to absorb
that burst cadence. This is latency/runway tuning, not sustained decoder
throughput debt.

The paced hardware gate delivered exactly 664 symbols in 17.71 seconds (37.49
symbols/s), decoded 844,800 PCM samples, and reached 250 PCM DMA blocks with
zero underruns. Its xHE job queue remained empty with about 204,800/384,000
bytes still buffered. Across the final two runs, the receiver reported
10.6--12.0 ms per OFDM symbol and FDK reported 46.2--49.2 ms per access unit.
The final run completed with zero dropped jobs and zero dropped PCM results;
nine bad-superframe results contained no samples and were filtered. Underruns
seen when an unpaced 15-second IQ recording loops are excluded: the
discontinuous RF loop tears down and
reacquires the DRM service rather than representing a compute or I2S deadline
miss. The paced wire-replay target above is the repeatable hardware gate.

At finite-stream teardown, already-decoded PCM beyond Dream's last complete
400 ms output block has no consumer. Such queue-full tail results are reported
as `discarded-tail-results`, separately from `dropped-results`; only the latter
indicates that a live consumer fell behind.

Zero-length results from invalid audio superframes are never inserted into the
PCM result queue. They do not contribute to `readySamples`, so enqueuing them
would make the exact-block consumer wait while empty pointers eventually
filled the queue; telemetry counts them separately as `empty-results`.
