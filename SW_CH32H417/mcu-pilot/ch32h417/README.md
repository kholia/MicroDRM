# CH32H417 V5F DRM receiver

See the [receiver build and wiring guide](../../README.md) for the current
1 MHz PCM5102 profile. This document retains the port's diagnostics and
development notes, including earlier hardware profiles.

## Raw ADC spectrum capture

For continuous IQ recording, host replay, filter analysis, and heap inspection,
see [the diagnostic tools guide](tools/README.md).

The standalone CH32 port of the STM32 spectrum diagnostic captures 16,384
PA3 samples at 2 Msps into a DMA buffer, stops the timer and DMA, then sends
the frozen buffer over native USB CDC. The decoder and DDC are not linked.
It uses the live receiver's ADC calibration, clock source and sampling mode.
Each transfer has an IEEE CRC-32 and the existing `H7SPEC1` header. The
formerly reserved header word carries the V5F core frequency, allowing the
host to report a DMA-measured sampling rate from the capture cycle count.

From the repository root:

```sh
make build-ch32h417-spectrum CH32_BUILD_DIR=build/spectrum
wlink --chip CH32H41X flash -a 0x08000000 build/spectrum/dream-ch32h417-spectrum.bin
python3 mcu-pilot/stm32h743-spectrum/tools/capture_spectrum.py \
  --port /dev/serial/by-id/usb-wch.cn_CH32H417-if00 \
  --captures 12 --fft-size 16384 --min-khz 0 --max-khz 0 \
  --title 'CH32H417 PA3 raw ADC spectrum' \
  --output /tmp/ch32-adc-fresh-full.png --csv /tmp/ch32-adc-fresh-full.csv \
  --save-npz /tmp/ch32-adc-fresh.npz
```

To redraw just the DRM channel without another hardware capture:

```sh
python3 mcu-pilot/stm32h743-spectrum/tools/capture_spectrum.py \
  --input-npz /tmp/ch32-adc-fresh.npz --fft-size 16384 \
  --min-khz 760 --max-khz 810 --floor-db -100 --ceiling-db -60 \
  --title 'CH32H417 PA3 around the DRM channel' \
  --output /tmp/ch32-adc-fresh-778k.png
```

The first hardware run completed twelve CRC-checked captures at approximately
1,999,893 samples/s after startup, with ADC codes 1669–2434 and no near-rail
samples. The strongest averaged FFT bin was 521.240 kHz; the 778–787 kHz
region was much weaker. In a later capture of the same external filtered output
used by an Airspy HF+ receiving at 778 kHz, twelve frames had ADC codes
1590–2461, mean 2039, and no rail hits. The 778–787 kHz mean was approximately
-86.9 dBFS per FFT bin, essentially the same as neighboring 9 kHz bands.
The strongest bins were instead around 335–357 kHz, near -29 dBFS. The wanted
DRM channel is not visibly above the raw ADC noise floor in that capture.
These are raw ADC observations, not a station ID or a measurement of Airspy's
internal gain. The separate 4x ADC-PGA capture at the present approximately
1.6 V input bias saturated all 196,608 samples at codes 4079–4095. The PGA
amplifies the DC bias as well as the RF. Do not enable 4x gain in the live
receiver with this bias; a new analog bias/headroom measurement would be
needed first.
Two later 1x captures again showed no broadband 778–787 kHz rise above
neighboring channels. In the latest requested retry, the 12-frame capture
measured a 778–787 kHz mean of -90.26 dBFS per FFT bin, versus -89.52 dBFS
at 765–774 kHz and -89.86 dBFS at 790–799 kHz. A weak bin near 792 kHz
appeared in earlier captures but was not a distinct carrier in the later one.
Use the CH32H417 `/dev/serial/by-id/` path for repeated captures because
the ttyACM number can swap with WCH-Link after re-enumeration.
The standalone spectrum image remains active after capture; the user can
restore the receiver with `make flash-ch32h417`.

## Live ADC and PCM5102A path

### nanoCH32H417 v1.0 wiring

The pin assignments below are for `nanoCH32H417-v1.0.pdf` and the current
`dream-ch32h417-live.bin`, not the earlier STM32H743/PA0 prototype.

| Connection | Nano board net / access | Firmware function |
| --- | --- | --- |
| RF ADC input | **A3 / PA3** on the board header (MCU pin 37) | ADC1 channel 3, 12-bit direct RF sampling |
| PCM5102 LRCK / WS | **PB12** | SPI2/I2S left-right clock output |
| PCM5102 BCK / BCLK | **PB13** | SPI2/I2S bit clock output |
| PCM5102 DIN / DATA | **PC1** | SPI2/I2S serial audio output |
| PCM5102 GND | Board **GND** | Common signal/power return |

The live receiver uses A3 / PA3 in both the V5F and optional V3F DDC paths.
Earlier firmware used PA2 (pad P21); rebuild and flash before moving the RF input.

PA3 has **no on-board RF bias or input protection** in this signal path. The
external preselector/anti-alias network must AC-couple the RF as needed, bias
the ADC input near mid-supply (about 1.65 V on a 3.3 V analog supply), and
keep instantaneous PA3 voltage within the ADC supply rails. Never connect a
raw antenna, a DC-coupled LNA output, or a 5 V signal directly to PA3. The
default live image samples at 2.5 Msps and tunes the 1 MHz channel center.

Power the PCM5102 breakout according to that breakout's specification and
share ground with the Nano board; its I2S inputs must accept 3.3 V logic.
The FFmpeg firmware sends 16-bit stereo I2S at nominal 32 kHz (48 kHz for
the FDK build) and does **not** output
MCLK/SCK, so use a DAC board that supports three-wire I2S. Board LEDs are PC3
(blue) and PC2 (green), active-low, but this live image does not drive them.
The separate WCH-LinkE USB-C is the programming/debug probe. The MCU's native
USB-C connection uses PA11/PA12 and exposes a diagnostic USB CDC port
(`/dev/ttyACM0` on the current test host). Device numbering can change;
use the MCU's native USB port for receiver logs, not the probe's serial port.
The CDC `c` command clears a latched fault by requesting a whole-chip reboot
after its acknowledgement has left the USB endpoint. The port disconnects and
re-enumerates; reopen the terminal if it does not reconnect automatically.
After the decoder stops on a terminal fault, the console continues feeding
the watchdog at 100 ms intervals so the fault remains visible until `c` is
received, following the STM32H743 diagnostic latch.

The hardware path uses DMA runway rather than an interrupt per RF sample:

- An external MW preselector/anti-alias filter, gain stage, and mid-supply
  bias drive ADC1 channel 3 on PA3. First-Nyquist operation requires that
  analog network to reject energy above the 1 MHz Nyquist edge and keep
  strong out-of-band blockers out of the 12-bit converter. The optional
  `LIVE_RF_INPUT_STRIDE=8` experimental build needs preselection against aliases
  spaced 250 kHz from the desired RF: for example, 531 kHz folds onto a
  wanted 781 kHz component. A mere 1 MHz anti-alias low-pass is insufficient.
- TIM3 divides the HCLK timer clock to trigger ADC1 at 2.000 Msps. ADC1 uses
  the SDK high-speed 12-bit mode and DMA1 channel 1 alternates between two
  1,600-sample, right-aligned raw banks in a single 3,200-sample circular DMA
  transfer; half/full completion raises 1,250 interrupts/s in total. Each
  bank gives the DDC 800 us before DMA can reclaim it. The earlier 800-sample
  banks gave 400 us and failed the first ownership recheck when DMA reached
  the next bank boundary before the ISR finished.
  The monolithic ISR selects the bank from those hardware flags and checks
  the remaining-transfer counter before and after DDC. Coalesced events or
  a bank reclaimed by DMA latch `fault=0x00000004` before publishing I/Q.
  `dm=` records where the ownership check failed: high nibble 1 means IRQ
  entry, 2 means the post-DDC recheck; the next nibble is bank+1, the next
  byte is the DMA event flags, and the low word is DMA `CNTR`. A full-transfer
  IRQ may read `CNTR=0` while circular DMA reloads; the upper bank is safe at
  that boundary. Channel flags are cleared using the SDK's global channel-1
  clear bit so a stale half-transfer flag cannot trip the recheck.
  Earlier images selected a double-buffer bank from the software interrupt
  count alone and did not detect this class of discontinuity.
  `ar=` first estimates ADC samples/s from the first 1,600-sample bank, then
  measures it over 512 bank intervals against TIM2's 100 kHz HB1 clock. The
  previous V5F `cycle`-based estimator reported about 4 Msps while CPU busy
  was about 50%; the finite, polling ADC capture measured about 2 Msps.
  Run `make -C mcu-pilot/ch32h417 adc-dma-test rf-ddc-test-2m-hp8` for the
  host ownership and live-bank geometry checks.
  The ownership fix has host regression coverage; live station acquisition
  with this change still needs board validation.
- Each completed bank is downconverted inside the highest-priority DMA ISR.
  A 32-bit NCO uses a 1,024-entry table whose packed word supplies sine and
  cosine in one packed read. The default live build applies a 17-tap
  RF FIR at every eighth 2 Msps ADC sample, then mixes at 250 ksps. The
  filter rejects all seven RF images of the wanted channel, plus the measured
  521 kHz blocker. The ADC midpoint is removed
  before mixing; omitting this step consumes CIC headroom even with no RF
  input. Two fractional ADC bits survive the RF FIR and mixer before gain.
  The host test measures 59–62 dB rejection of the 521/531/537 kHz
  folds and +0.72 dB end-to-end response at the 12 kHz wide-channel edge. The 9 kHz USB
  channel has less edge loss. `LIVE_RF_INPUT_STRIDE=1` retains the full-rate mixer and
  8:1 CIC. `LIVE_RF_INPUT_STRIDE=2` retains the three-tap high-pass path,
  which measured only a small CPU improvement. For a preselected stride-8
  experiment, set `LIVE_RF_PREFILTER_8X=0`. The original 5 Msps/20:1 CIC
  remains available in host tests. The filtered monolithic gain defaults are 3
  pre-channel and 2 post-channel bits; split mode uses 1 and 1. The previous 25-tap image filled its
  I/Q ring by DMA bank 231, with `cpu=1000/0` and more than 22,000 CIC
  clips. The shorter filter and lower gain still need live board validation.
  `ds=` reports CIC/resampler/channel saturation if a stronger input
  overloads this gain on the board. `LIVE_RF_CIC_GAIN_SHIFT` and
  `LIVE_RF_POST_GAIN_SHIFT` may be overridden at build time.
  The first 49-tap anti-alias image exceeded its DMA ownership window on the
  second bank (`dm=0x2204062a`, `ddc=316263` cycles against a 320,000-cycle
  interval). The 17-tap filter uses nine symmetric multiplies per 250 ksps
  sample, down from thirteen in the 25-tap image. Host tests also report zero
  clips in the strong-adjacent case; its live bank timing still needs measurement.
  A 24-phase, 39-tap low-pass directly converts
  250 ksps to exact 48 ksps complex I/Q (ratio 24/125). The FIR executes only
  at its 48 ksps output rate. The monolithic image reads those coefficients
  from flash to reserve shared SRAM for the larger DMA banks; its CPU-only
  CDC OUT ring occupies the remaining V3F spare RAM. A second allocation-free
  79-tap symmetric FIR
  selects the 9 kHz DRM channel at 48 ksps. It is flat to 9 kHz, within
  0.32 dB at 9.5 kHz, exceeds 59 dB rejection from 12 kHz, and rejects the
  Pune 792 kHz AM carrier at +14.06 kHz by about 80 dB. Symmetry reduces it
  to 39 paired MACs per I/Q channel and 40 stored Q15 coefficients; packed
  I/Q history consumes 512 bytes of fixed state and no heap.
  The STM32H743's full packed NCO lookup is too slow in CH32 flash: the first
  live 1,600-sample bank took 730,777 cycles against a 320,000-cycle deadline.
  The monolithic image now copies its 1,024 sine values into 2 KiB of V5F
  DTCM and reads cosine a quarter-turn later. This removes the quarter-table
  branch without a flash load per ADC sample. `LIVE_RF_NCO_STYLE=quarter` and
  `LIVE_RF_NCO_STYLE=flash` retain the earlier paths for comparison. All three
  produce identical tested I/Q samples. The first live bank with the sine
  table still took 350,805 cycles against a 320,000-cycle deadline and latched
  `fault=0x00000004` with `dm=0x21...`: DMA had reclaimed that bank. The
  8-sample CIC loop now stays rolled on RV32 to avoid GCC's accumulator/phase
  spills. Before enabling ADC DMA, startup also runs one synthetic bank
  through the complete DDC, then resets its state; this warms the code and
  all resampler phases without changing the first real I/Q sample. The host
  sample-exact test covers the reset. Steady-state timing and acquisition with
  these changes still need board measurement.
- The monolithic FFmpeg build uses an 8,192-pair SPSC I/Q ring, giving DREAM
  170.7 ms of scheduling runway. Its first 4,096 pairs occupy DMA-accessible
  SRAM and the remaining 4,096 occupy V5F DTCM. A 174 KiB acquisition/SBR
  overlay frees the required 16 KiB while preserving the 296 KiB DREAM heap.
  Other live configurations retain the 4,096-pair ring (85.3 ms). The
  ADC ISR never allocates or invokes DREAM. It latches and stops capture on a
  DMA error, missed 800 us DDC deadline, or I/Q overrun instead of silently
  reusing corrupted samples.
  An isolated I/Q overrun (`fault=0x00000080`) now tears down the receiver
  and restarts acquisition after validating heap and stack health. `iqr=`
  counts these restarts; per-attempt ADC/IQ/PCM and CPU counters reset, while
  `first=` preserves the original fault and its original attempt's ADC block.
  `iqwhy=interrupted-stage/slowest-stage/max-cycles` survives each restart:
  the first field snapshots the foreground stage at the dropped IQ block;
  the other fields identify the largest completed compute stage in that
  failed attempt (input/output waits excluded). Divide cycles by 400,000
  for milliseconds at 400 MHz. A stage maximum can come from an earlier call;
  it is not necessarily the duration of the stage interrupted by the overrun.
  DMA, DDC deadline, memory, stack, and combined faults remain fatal.
  Split-mode IQ overruns recover only after the V3F STOP/reset acknowledgement.
  Recovery does not extend or disable the watchdog.
  A rising `iqr=` still indicates insufficient worst-case scheduling runway;
  it is not evidence of sustained real-time RF decoding.
  `V3F_DDC=1` now builds the same 17-tap RF filter in the V3F
  frontend before 8:1 sampling. The V5F checks the V3F filter/gain echo at
  startup, and an isolated IQ overrun waits for V3F STOP/reset acknowledgement
  before restarting the receiver. The filtered split passes the sample-exact
  host composition test and ELF audits. Its first board run held the V3F ISR
  to 28,584 cycles maximum against a 40,000-cycle deadline, with no faults or
  dropped pairs across 102,941 ADC banks. A later 17-tap, gain-1/post-gain-1
  on-air run reached 16,043,208 V3F ADC banks with no DDC or I/Q faults or
  clips; the V3F maximum was 32,966 cycles against a 40,000-cycle deadline.
  It still had no frequency matches or DRM lock, so on-air lock/audio remains
  unverified. Sparse `av=`, `iv=`, and measured `ar=` split telemetry shows a healthy
  2 Msps ADC centered near code 2048. The probe samples across all eight
  decimator phases; sampling every eighth value gave a false low bias in an
  earlier run. The gain-3/post-gain-2 split run accumulated CIC and output
  clips, so the split default is gain-1/post-gain-1. Use a separate build
  directory for this layout, for example `make -j4 build-ch32h417 V3F_DDC=1
  CH32_BUILD_DIR=/tmp/ch32-split-filtered` from the repository root.
  After restoring this image from the 4x PGA diagnostic, a fresh 90-second
  run reached 239,475 V3F blocks with `fault=0`, `iqr=0`, `ds=0/0/0`, and
  `v3=1/1/239475/0x00000000/239510/5`; its maximum V3F block was 32,911
  cycles. Acquisition again found zero frequency matches (`acq=398/0/0`).
  After the latest requested retry, another one-minute run reached 154,142 V3F
  blocks, with no faults or clips and a maximum of 32,899 cycles; acquisition
  still found zero frequency matches (`acq=256/0/0`).
  Live frequency acquisition defers its FFT when more than 512 IQ pairs are
  queued (`afdef=` counts these deferrals). It keeps accepting input into
  its rolling history and preserves the accumulated spectra; search resumes
  after the backlog drains. This reserves about 160 ms for the search burst
  in the 8,192-pair build (74.7 ms with 4,096 pairs)
  instead of running it against an already full queue. Offline replay is
  unchanged. This can increase acquisition latency under processing load.
  With the original 6,144-point acquisition FFT, a measured `freq` call took
  69,333,207 cycles (173 ms), slightly longer than the 8,192-pair ring's
  171 ms runway, and the queue filled to 8,185 pairs. The FFmpeg live image
  now uses four mode-B symbols per acquisition FFT (4,096 real points and a
  radix-2 2,048-point KISS plan). Frequency-pilot offsets remain exact bins.
  The shorter call's cycle cost and sustained FAC/SDC lock still need a board
  measurement; the FDK profile retains the original six-symbol window.
  FAC/SDC/MSC block decoding uses the same 512-pair headroom threshold;
  `fecdef=` counts those scheduling deferrals. The FAC FIFO holds two blocks
  so the following frame can accumulate while a pending FAC decode waits.
  `iqwhy=fac`, `sdc`, or `msc` identifies the specific decoder stage if a
  remaining burst still overruns the IQ ring. These guards do not change
  FEC metrics, iterations, or decoded bits, and are absent in offline replay.
  Run `sh mcu-pilot/ch32h417/tools/test_main_restart.sh` from the repository
  root for the host test of retry ordering, fatal-stop and init-failure paths.
- The USB input's 101-tap Hilbert filter copies its coefficients into V5F
  SRAM before capture starts. Reading the flash table in this inner loop
  caused immediate overruns on CH32; the STM32H743's cached flash had hidden
  that cost. The coefficients and filter calculation are unchanged.
- SPI2/I2S drives a PCM5102A in 16-bit Philips master-transmit mode at 32 kHz
  for FFmpeg, matching its native PCM output (48 kHz for FDK):
  LRCK/WS is PB12, BCK is PB13, and DATA is PC1. MCLK is not required. DMA1
  channel 5 consumes a 4,096-sample stereo ring in two halves. If the integer
  I2S divider cannot produce the exact requested rate, it is biased to the next slower
  rate so queue backpressure replaces periodic audio underruns; its clock and
  divider are also reported.
- I2S starts only after a complete xHE frame of runway is queued. An underrun
  stops DMA before stale audio can loop, remains latched in telemetry, and the
  next PCM callback refills and restarts the engine.
- Both DREAM callbacks use 32-bit pair copies when aligned, block with `wfi`
  for backpressure, and allocate nothing. Only the bounded RF DDC loop runs
  in an IRQ; DREAM and xHE-AAC remain in thread context. The two machine-mode
  DMA handlers use direct flag-register accesses and return with `mret`; the
  ELF audit enforces both properties.
  As in the STM32 implementation, a full PCM queue yields to RF processing
  when the IQ ring reaches three-quarters capacity; any discarded PCM tail
  is counted in `pcm_dropped_samples`.

Hardware validation of this monolithic FFmpeg configuration at 778 kHz USB,
9 kHz bandwidth and 2 Msps ran for 90 seconds with advancing ADC/IQ counters,
no faults, no receiver restarts and a peak IQ backlog of 2,924/8,192 pairs.
A second 90-second run after restoring the live image also had no faults or
IQ restarts; its peak backlog was 4,070/8,192 pairs. The logs are
`/tmp/ch32-hilbert-ram-live.log` and `/tmp/ch32-final-live.log` on the test host.
This proves capture stability for that run; no valid station or live audio
was acquired with the antenna connected during that test.
An additional 10-second recorded-IQ diagnostic stalled without a final
result, so it does not qualify this build's PCM decoding.

To monitor the native USB port with automatic reconnect after flashing:

```sh
python3 mcu-pilot/ch32h417/tools/monitor_live.py \
  --port /dev/ttyACM0 --seconds 90 --log /tmp/ch32-live.log
```

`dream_ch32_audio_io_telemetry` latches ADC/DMA, DDC deadline, I/Q overrun, and
PCM faults; raw/DDC/IQ counts; maximum DDC block cycles against its 400 us
deadline; queue depths and callback waits; decoder lock/SNR; allocator
current/peak/failures, live-block count, largest contiguous free extent,
allocator-integrity masks; painted stack headroom; and watchdog feeds/reset
cause. The bounded integrity/fragmentation walk is sampled only once per 256
receiver calls so it does not become hot-path memory traffic. The selected RF
frequency, actual sample rates, and clock divisors are explicit.
The default live profile tunes the center of the 1 MHz DRM channel.
The RF ADC samples at 2.5 Msps so the full 995–1005 kHz channel lies below
Nyquist. The DDC feeds signed zero-IF I/Q to DREAM at 48 ksps.
Set `RF_INPUT_MODE=usb RF_TUNE_HZ=778000` for Pune's legacy lower-edge
tuning at 2 Msps. `WIDE_DRM=1` defaults to that USB profile for the 18 kHz
allocation. The centered profile uses the monolithic V5F receiver. The split
V3F build keeps the 2 Msps USB profile and needs a separate build directory.

The DecDRM bench station uses mono xHE-AAC, matching the FFmpeg live decoder.
For USB audio without an external DAC, build with `PCM_OUTPUT=0`.

`dream_ch32_audio_io_publish()` is a weak no-op hook for non-blocking UART/SWO
export.

The independent watchdog has an approximately 26-second timeout. It is fed
from advancing receiver status callbacks only while the allocator structures,
allocation counters, stack runway, DMA deadlines, and audio queues remain
healthy. A deadlocked decoder or any latched integrity/real-time fault therefore
causes a reset instead of leaving silent or stale audio running. The following
boot exposes whether that reset came from the watchdog.

The produced binary is the V5F payload linked at `0x00010000`. CH32H417 reset
still enters the V3F: a tiny first-64-KiB bootstrap must set the system clocks,
call `NVIC_WakeUp_V5F(0x00010000)`, and enter STOP/WFE. The SDK's V3F
`Run_Core_V5F` examples provide that board-specific launcher; it is deliberately
not linked into this V5F image or counted as active receiver SRAM.

For the experimental FFmpeg mono xHE-AAC path, build a combined flash image
with `make -C mcu-pilot/ch32h417 live-image-ffmpeg
CROSS_COMPILE=riscv64-unknown-elf-`. The output is
`build-ffmpeg/dream-ch32h417-live.bin`; it contains the dormant V3F launcher
and the live V5F ADC/I2S receiver. Its current V5F `.bss` allocation is
901,344 bytes (880.2 KiB, including the reserved stack and heap), plus 444
bytes of initialized data and roughly 4 KiB used by V3F, within the chip's
896 KiB physical SRAM. The current V5F ELF has 898,448 bytes of text/rodata.
Its reset continuation runs from ITCM and enables the V5F instruction cache for the
firmware flash partition before entering `main`. The link asserts bank
boundaries, the V3F highcode gap, and
the total SRAM cap. On-board no-lock acquisition has run at real ADC rate for
three minutes without DDC misses or I/Q overruns, but sustained RF lock and
xHE audio are still unqualified; the USB IQ fixture is the separately tested
decoder path. FFmpeg's generic support code still pulls in
software double-precision helpers, so the FDK-only no-soft-float audit does
not apply to this backend.

### Current CH32H417 real-time budget

The all-`-O3` FFmpeg/DREAM IQ fixture completes a full Pune replay at
**0.679 V5F core** on two repeated 400 MHz board runs, down from about
**1.80 cores**, while producing the same 3,866,624-sample PCM hash,
`30d89de2882a6bff`. Three changes account for the latest gains: quantizing
the eight unique fixed-point Viterbi branch metrics once per trellis bit
instead of 64 times, packing the pair of survivor decisions together, and
placing the saturating-add overflow case on a predicted-cold branch. The
overflow behavior remains intact; the randomized packed-Viterbi test passes.
The separate live 2 Msps/stride-8 DDC measurement is about **0.122 core**;
adding those independently measured workloads gives an indicative
**0.801 core** before ADC, I2S, USB, or interrupt contention. This is
essentially at the 0.80-core decoder-plus-DDC target, but leaves no proven
margin and is not a live full-radio headroom measurement. The fixture's synthetic
5-Msps DDC stress benchmark (about 0.659 core) is a different operating point
and must not be added to the live budget. Merely copying the Viterbi butterfly
or decoder into ITCM was slower in A/B tests. Optional
`DREAM_CH32_VITERBI_PROFILE` enables per-phase cycle counters.

The older measurements below describe the earlier, pre-quantization builds.

On the 400 MHz V5F, an 800-sample/400 us ADC block has 160,000 cycles.
The 2 Msps preselected DDC ran for a three-minute, no-lock live ADC soak
with zero ADC/IQ overruns and zero DDC misses. The initial 105,496-cycle
**maximum** block is not the steady cost: a cumulative cycle counter measured
25,182 cycles/block, or 0.157 core. The optional 55-tap narrow filter
reduced that to 22,239 cycles/block (0.139 core). Trimming six Q15 taps at
each end of the 39-tap resampler reduced it again to 19,583 cycles/block
(0.122 core), a measured 22% DDC speedup versus the initial image. In the
last configuration, the resampler took about 7,052 cycles/block, channel
selection 8,367, and the remaining mixer/bookkeeping 4,164. These figures
include stage-timing instrumentation, so production cost may be slightly
lower. The fast profile kept 78.2 dB adjacent-AM rejection, but RF image
rejection dropped from 75.7 to 67.0 dB; it remains optional pending live
reception testing. The analog preselector is still mandatory because the
2 Msps/eighth-sample profile folds a 531 kHz blocker onto the wanted tone.

Separately, a full Pune IQ replay through the FFmpeg/DREAM fixture with the
single-size FAC/TCX sine-window lookup consumed **0.943 core** after
subtracting USB receive waits and transmit time. It produced 3,866,624 PCM
samples (`30d89de2882a6bff`), accepted 434/472 audio frames, and ended with
clean allocators. Against the preceding same-board image, xHE stage cycles
fell 4.7% and whole-fixture compute fell from 0.967 to 0.943 core. The
combined estimate is still **about 1.065 cores** with the separately measured
0.122-core live 2 Msps DDC, before ADC/I2S contention: the complete
single-V5F radio is **not yet faster than real time**. Do not substitute the
fixture's separate 5 Msps DDC microbenchmark for this live-profile estimate.
The live soak did not have a DRM lock or xHE audio and cannot establish audio
headroom. Further work must focus on the decoder and FEC as well as DDC.

The FFmpeg FAC/TCX change reuses `ff_sine_256` only for the observed
128-sample FAC length; other lengths retain the original scalar path. It adds
1,148 bytes to the linked V5F image (678,678 to 679,826 text bytes), not the
roughly 59 KiB incurred by referencing FFmpeg's generic window-pointer array.
The PCM hash changes because the precomputed window differs in rounding from
repeated `sinf()`; the host 49-AU check still decodes without errors and has
0.981 best-lag correlation and 14.24 dB best-lag SNR against FDK. This is
not bit-exact FDK parity or a live RF/audio qualification.

The V5F has hardware single-precision RV32F, enabled with
`-march=rv32imafc_zicsr_zifencei -mabi=ilp32f`. DDC deliberately uses
fixed-point integer arithmetic; its per-sample path has no division. The
measured MAC-heavy FIRs, rather than software floating point or division,
were the DDC bottlenecks. Build and check the optional fast RF profile with
`LIVE_RF_SHORT_NARROW=1 LIVE_RF_TRIM_RESAMPLER=1` and
`make rf-ddc-test-2m-fast-preselected` before using it on a live signal.

The latest instrumented full replay attributes about 0.409 core to xHE
synthesis, 0.085 to FEC metrics, and 0.118 to Viterbi. These are diagnostic
subdivisions and are not additive to the parent receiver stages. This
identifies xHE, FEC, and RF FIR work as the first optimization targets;
compiler flags alone cannot bridge the gap.

## SRAM phase overlay

Frequency acquisition and xHE-AAC never need their large worksets at the same
time.  The 190 KiB `.fdk_bulk` linker arena therefore has two checked owners:

1. `CAudioSourceDecoder::PrepareForAcquisition()` synchronously closes FDK.
2. The handoff refuses to proceed if *any* FDK fast, bulk, or codec-overlay
   allocation remains live.
3. `CFreqSyncAcq::InitInternal()` directs its histories, spectra, and KISS
   plan/scratch into the borrowed bulk arena. Hamming coefficients are emitted
   by a recurrent oscillator directly into KISS input instead of being stored.
4. TimeSync holds a second checked claim for its acquisition-only correlation
   work. The reference-counted handoff cannot return SRAM while either engine
   retains a block; its tracking history stays in the primary heap.
5. Normal receiver allocations immediately return to the 180 KiB DREAM heap.
   If acquisition fills `.fdk_bulk`, it may spill into otherwise-idle space in
   that primary DTCM arena. Spills are tagged, accounted, and must be freed
   before the checked handback can complete.
6. On acquisition success or cancellation, every acquisition object performs
   a capacity-releasing free.  The handoff traps if one byte remains live.
7. FDK bulk metadata is reconstructed before xHE-AAC may open.

The frequency-acquisition live set is now streamed instead of retaining peak
indices, correlation candidates, and Hamming expression temporaries. Its
conservative combined 64-bit host acquisition peak is 220,112 bytes. With the
190 KiB physical overlay, at most 25,760 bytes spill into DTCM in the recorded
replay; the conservative host primary bank peaks at 178,272 of 184,320 bytes.
The allocator test enforces spill ownership and safe reselection while another
acquisition client has live blocks.
Allocation exhaustion, overlapping ownership, a leaked decoder, and an
incomplete return all fail deterministically instead of corrupting audio state.

The target also drops the pre-lock sample replay.  Starting synchronization on
the next fresh block costs about 384 ms of initial history, but shrinks each
of the cyclic complex FIFO's ring and staging vectors by 147,456 bytes: a
294,912-byte (288 KiB) live-heap reduction at 48 kHz, while eliminating the
replay mix/copy traffic. The standard 192 kHz qualification capture reaches the
frequency oracle, opens xHE-AAC, receives Journaline, and reports FAC/SDC/MSC
lock. The small 48 kHz stress fixtures used below detect the Journaline service
but do not contain usable Journaline objects or decoded audio; they repeatedly
exercise acquisition and reconfiguration.

## Deterministic heap and hot-path audit

The target overrides libc allocation and C++ `new` with one fixed, coalescing,
first-fit arena. Blocks and payloads are 16-byte aligned, satisfying the
receiver's aligned DSP objects as well as the `new`/`malloc` contract. There is
no hidden fallback heap. Statistics are split across
boot, receiver initialization, acquisition, steady-state, audio, and
Journaline. `dream_ch32_allocator_checkpoint_now()` and
`dream_ch32_allocator_checkpoint_is_quiet()` provide an O(1), non-perturbing
proof that an interval made no allocation, free, or failed allocation.
`freeze()` remains the stricter qualification tripwire and rejects any later
allocation.

The FDK 48 kHz bounded replay with the original six-symbol acquisition window,
using the conservative 181 KiB LP64 host arena, reports:

```
process calls:                 1157
heap-quiet / heap-active:      1108 / 49
all Dream allocation events:   348
allocation failures:          0
Dream combined peak:            364,432 bytes (64-bit host ABI)
Dream physical primary peak:    170,080 bytes (includes overlay spill)
logical acquisition peak:       220,144 bytes
acquisition spill peak:          25,760 bytes
post-destruction live set:            96 bytes / 2 stable host blocks
Journaline service detected:    yes
```

For the FFmpeg live image's four-symbol window, the same known-good 778 kHz
host capture reports 532,480 PCM samples, Journaline service detection, and
zero allocation failures. Its 300 KiB LP64 host arena peaks at 264,016 bytes
in the primary heap and 158,704 bytes in the acquisition overlay, with no
overlay spill. The longer reacquisition replay also passes with zero failed
allocations. These are host memory and decoder checks, not measured V5F cycle
counts.

The physical primary peak is down 90.0% from 1,701,456 bytes; the simultaneous
primary plus acquisition peak is down 80.9% from 1,910,904 bytes. The remaining 49
active calls are acquisition or graph reconfiguration, not per-symbol
arithmetic. Major changes include packed Viterbi traceback bits, in-place bit
interleaving, fixed stack Levinson and KISS scratch, scalar
regression/order-statistic kernels, packed contiguous `CMatrix` payloads,
three-byte equalized cells, direct transfer-buffer views, compact puncturing
schedules, explicit payload-storage destruction on loss of lock, and a scalar
robustness-mode oscillator replacing four streamed cosine tables. The MCU also
uses one-output FAC/SDC/MSC splitters: their unused downstream-RSCI copies are
neither allocated nor written. The disabled RSCI endpoints are flat no-op
objects rather than buffered/vtable-bearing module hierarchies, and upstream
RSCI no longer performs a receiver-construction heap allocation.
Only the selected audio and data stream (including Journaline) receive a
second-stage MSC transfer FIFO; before SDC selection, stream zero alone is kept
as the audio fallback. Unselected demultiplexer buffers are cleared rather than
allowed to accumulate. This removes the otherwise lazy 2,448-byte FIFO for
each unused stream and prevents a deterministic-arena failure during
reacquisition without discarding either selected service.
The V5F build also shares one immutable parity LUT and one aligned trellis
workspace across all serialized MLC engines. This removes 16,840 bytes of
duplicated static receiver state (and 604 bytes of code) without changing the
decoded bit path.

The two cell-mapping matrices that were repeatedly destroyed and rebuilt are
now fixed MW-only workspaces. Their 10,305 one-byte map cells, 10,305 two-byte
pilot cells, and 144 row views consume a linker-visible 34,947 bytes and perform
no heap allocation. The bound covers DRM occupancies SO_0 through SO_3 (up to
10 kHz); an accidental 18/20 kHz SW configuration traps instead of overrunning
storage. This removes the reproduced failure where a 10,305-byte request saw
ample aggregate free space but only a 9,760-byte largest hole.

The compact cell's E5M3 reliability conversion is specialized for its stored
domain. Normal values expand by rebiasing IEEE-754 bits and the seven
subnormal codes use one exact multiply; the generic half-float loop is gone.
Every 4-, 16-, 64-, and hierarchical-QAM metric loop expands reliability once
per cell instead of repeating it for each candidate distance. The V5F object
now has 17 expansion call sites instead of 69, and metric writes use one shared
direct E5M3 encoder call rather than `Set -> FloatToHalf`. An exhaustive
248-code decoder check and 100,000-pattern encoder check enforce bit identity;
the ELF audit enforces the hot-loop assembly shape.

The target primary arena remains a conservative 180 KiB. After removal of the
MSC carrier FIFO, the short-I/Q LP64 replay's primary peak fell from 178,576 to
170,080 bytes and its exact passing floor fell from 181 to 173 KiB; 172 KiB
fails deterministically on a 10,992-byte channel-estimator allocation. The
longer reacquisition trace still uses a 184 KiB LP64 arena because its 32-byte
headers and fragmentation differ from RV32's 16-byte layout. Capacity is
judged by the largest contiguous extent as well as aggregate live bytes, so the
linker reservation will not be cut from a single aggregate high-water number.

The CH32 demapper no longer allocates the 8,463-byte full-frame MSC carrier
FIFO. It scatters each three-byte compact cell directly into the symbol
deinterleaver matrix during the existing carrier-map scan. Since a 400 ms
logical MSC frame can end partway through an OFDM symbol, only that symbol's
small tail is staged; it is drained after the completed matrix row has been
consumed. A synthetic Mode-B/SO_3 proof covers all three physical frames,
both logical-frame crossings, exact deinterleaver permutation, compact-cell
identity, partial-frame reset, and both short and long interleaver depths. This
is also the intended ready/valid boundary for a future RTL implementation.

`CParameter` is embedded in the already-static receiver rather than allocated
behind an owning reference. The old destructor never released that reference,
and the input/output interface shutdown paths also closed objects without
deleting them. Those restart leaks are fixed. `memory-lifecycle-run` constructs,
runs, and destroys the full receiver 32 times without reinitializing either
allocator, then requires current bytes, live blocks, largest free extents, FDK
state, and failure counters to return exactly to the stabilized first-cycle
signature. The run executes 11,075 Dream allocations with zero failed or
invalid frees and no retained-byte or fragmentation slope.
The separate in-session reacquisition replay uses a 184 KiB LP64 arena to
account for its 32-byte host block headers; the linked RV32 allocator uses
16-byte headers and remains 180 KiB.

`memory-soak-run` extends this to 4,096 full receiver lifecycles without
reinitializing the arenas: 17.1 hours of recorded-I/Q-equivalent input. Every
64 cycles it emits one `SOAK,version=1,...` CSV record, flushes it immediately,
and exits at the first result drift, retained block/byte, shrinking largest
extent, allocation failure, invalid free, or structural-integrity failure.
Both DREAM and FDK integrity walkers have a strict traversal bound and verify
arena bounds, physical block adjacency, bidirectional links, coalescing, overlay
ownership, and byte accounting without allocating.

`sanitizer-run` builds the complete native graph in a separate directory with
Clang AddressSanitizer and UndefinedBehaviorSanitizer, then exercises xHE-AAC,
128 receiver lifecycles, and the concatenated reacquisition stream. ASan can
see stack, global, and ordinary host-memory boundaries. It treats each fixed
allocator arena as one global object, so an overrun from one arena allocation
into its neighbor is not automatically an ASan boundary; the structural
validators above provide the complementary intra-arena check. Apple Clang's
ASan has no LeakSanitizer support, so leak detection here comes from the exact
live-block/current-byte teardown invariants rather than `detect_leaks`.
FDK's portable fixed-point kernels deliberately use signed wraparound and
signed left shifts to spell DSP operations, so the sanitizer build excludes
only those two UBSan classes; bounds, alignment, null, object-size, lifetime,
and the rest of `undefined` remain active.

The repeatable analysis gate is `analysis-all`. It performs a high-signal
Apple/LLVM Clang warning compile, path-sensitive analysis of the 180 embedded
translation units, the full sanitizer decode/lifecycle suite, and 4,096
deterministic mutations of the Journaline and raw-DEFLATE input boundary.
`analyze-clang` emits merged SARIF under `build/analysis/clang-analyzer/` and
rejects every fingerprint not present in the checked-in legacy baseline. The
baseline currently contains 71 findings, concentrated in FDK fixed-point/table
preconditions and DREAM's custom vector model; they remain visible technical
debt rather than being reported as fixed. `analyzer-baseline-update` is an
explicit review operation and is never run by the gate. A persistent
coverage-guided `fuzz` target uses libFuzzer when its runtime is installed.
`tidy` exports per-translation-unit YAML fixes and fails clearly when
`clang-tidy` is unavailable. On Linux, `sanitize-linux` adds LeakSanitizer to
the end-to-end xHE-AAC and receiver lifecycle runs.

FAC and SDC remain available during acquisition, so service and Journaline
discovery are preserved. MSC cells are discarded until the acquisition/FDK
bulk overlay has been returned; this prevents an early pair of FAC CRC passes
from constructing the large MSC graph on top of acquisition storage.

The MCU data path is deliberately Journaline-only: MOT slideshow, Broadcast
Website, EPG, and experimental data decoders are excluded while desktop DREAM
keeps its original behavior. Journaline is lazy, has a real 12 KiB payload-plus-
object byte ceiling, and uses three fixed lookup/watch slots instead of allocating
tree and list nodes. The legacy decoder previously recorded but never enforced
its byte limit, leaked evicted objects, and leaked every cached object on reset;
all three paths are now bounded and releasing. A hostile test starts at the
208,960-byte observed steady-state high-water mark and cycles 32 maximum-size
4,092-byte objects. Journaline adds at most 8,656 bytes, reaches a 217,616-byte
total primary peak, incurs no allocation failure, and returns exactly to the
steady baseline after decoder deletion. Maximum-sized objects reduce the live
cache to two; normal smaller objects can use all three slots. The embedded cache
evicts before allocating an incoming object, avoiding a third transient
4,092-byte payload and its memory traffic. A retransmission with an unchanged
revision now updates its age directly with zero allocations, frees, or payload
copies.
Menu rendering now queries child availability directly instead of copying as
much as 4,092 bytes per link. Malformed objects retain a bounded diagnostic
title on the MCU rather than expanding their payload into a hex dump and many
heap strings.

The linker now uses the SRAM banks as follows:

- ITCM: initialized/static state, the 9 KiB FDK-fast arena, and 16 KiB stack.
- DTCM: one deterministic 180 KiB DREAM arena.
- SHARED: the mutually exclusive 190 KiB acquisition/FDK-bulk arena followed
  by 8,000 bytes of raw RF ping-pong DMA, a 16 KiB complex-I/Q ring, and an
  8 KiB I2S buffer. A separate 32 KiB PCM transfer bank now publishes bounded
  prefixes directly to the sink rather than reserving a full 400 ms frame.

The current GCC 16 RV32 build reserves about 491 KiB for the decoder core
(82% of the 600 KiB design budget), plus 32 KiB of DMA/SPSC runway and 32 KiB
of PCM transfer storage. The complete ELF accounts for about 555 KiB of SRAM
(92.5%). The linker enforces a 510 KiB interim core cap, 32 KiB DMA cap, and
600 KiB complete-image cap; 75% remains an optimization goal, not a measured
claim. Flash is about 606 KiB in this build. The longer Pune IQ recording
still exceeds the 180 KiB primary heap in the LP64 host replay, so target
fixture qualification must precede a claim of SRAM fit.
On-board ADC spectral and cycle-deadline qualification remains mandatory.

The decisive audio-lifetime change aliases FDK's Core5 synthesis workspace
with DREAM's PCM output allocation. Core5 is reduced from two frames to one
16 KiB stereo frame; when MPEG-D DRC needs planar samples, the already-live
Core2 scratch temporarily holds the right channel. The limiter then compresses
32-bit samples into the first half of the same storage as 16-bit PCM. Compared
with the previously uncounted 27,680-byte DREAM PCM buffer plus 32 KiB Core5,
this removes about 44 KiB of simultaneous production storage and avoids a
separate full-frame copy.

## Verification

```sh
make -C mcu-pilot/ch32h417 allocator-test
make -C mcu-pilot/ch32h417 runtime-test
make -C mcu-pilot/ch32h417 rf-ddc-test
make -C mcu-pilot/ch32h417 bandwidth-budget
make -C mcu-pilot/ch32h417 journaline-cache-test
make -C mcu-pilot/ch32h417 xhe-pcm-test
make -C mcu-pilot/ch32h417 memory-profile
mcu-pilot/ch32h417/build/native-profile/dream-memory-profile \
  mcu-pilot/assets/spyserver_778k_48k.cs8 180
make -C mcu-pilot/ch32h417 memory-lifecycle-run
make -C mcu-pilot/ch32h417 memory-reacquisition-run
make -C mcu-pilot/ch32h417 memory-soak-run
make -C mcu-pilot/ch32h417 sanitizer-run
make -C mcu-pilot/ch32h417 analyze-clang
make -C mcu-pilot/ch32h417 warnings-clang
make -C mcu-pilot/ch32h417 fuzz-smoke
make -C mcu-pilot/ch32h417 analysis-all
# Extended jobs when the corresponding LLVM/Linux runtimes are installed:
make -C mcu-pilot/ch32h417 tidy
make -C mcu-pilot/ch32h417 fuzz
make -C mcu-pilot/ch32h417 sanitize-linux
# Or run xHE-AAC, reacquisition, and the 4,096-cycle receiver soak together:
make -C mcu-pilot/ch32h417 soak
make -C mcu-pilot/ch32h417 -j4 \
  CROSS_COMPILE=/Users/user/.platformio/tools/toolchain-riscv32-esp/bin/riscv32-esp-elf-
```

The current V5F-linked image is 620,052 bytes of text, 384 bytes of initialized
data, and 567,840 bytes of NOBITS storage, including the explicit FDK/DREAM
arenas, DMA buffers, PCM transfer bank, and stack. The linker asserts the
600 KiB hardware ceiling, 510 KiB interim core cap, and 32 KiB DMA cap. The
build audit verifies the
single-float ABI, real machine-interrupt returns, allocation-free I/O driver,
production DRM graph, xHE-AAC, Journaline, and checked phase overlay. The FDK
target accepts only the
DRM and raw transports used by production and the regression fixture; ADIF,
ADTS, LATM, and LOAS return unsupported without retaining their parsers. Hosted
file/stdio logging is replaced by bounded no-device shims on the MCU.

The target compiler emits stack-usage records and rejects any individual frame
above 6 KiB; the current maximum is 5,248 bytes. Removing FDK's unsupported
coupling-channel parser reduced
`CAacDecoder_DecodeFrame` from a 35,568-byte frame to 1,008 bytes; the measured
xHE concealment and Journaline rendering call chains are each below 12 KiB, so
the linker reserves a 16 KiB V5F stack with 4 KiB for callers and bounded
interrupt nesting. The image paints and reports its minimum stack headroom;
capturing that value during hostile on-board RF remains mandatory.

The receiver's 25 stage profilers use U-mode `cycle` and `instret` on V5F;
the V5F startup enables their `mcounteren` bits before entering U-mode. Their
target-only layout omits the unused microsecond accumulator, shrinking the
counter bank from 800 to 600 bytes while adding each stage's worst-call cycle
count. `dream_profile_get_stats()` is forced into the linked image so a UART
publisher or debugger can read totals, call counts, average cycles, CPI, and
the worst call without changing the measured graph.

## Memory-bandwidth budget

The SDK exposes cycle and retired-instruction counters, but no documented last-level data-byte
or cache-miss counter, so a single claimed "MB/s" hardware number would be
fiction. Use three complementary measurements:

1. Account compulsory and implementation traffic per stage on the host in
   bytes per DRM frame and bytes per output sample. Count vector element reads,
   writes, table reads, explicit copies, clears, and DMA traffic separately.
2. On V5F, record stage cycles, instructions, CPI, worst-call cycles, ring high
   watermarks, and DMA deadline misses. Repeat with each hot workspace in DTCM
   and shared SRAM; the cycle delta measures placement sensitivity.
3. Repeat the stage run with ADC and PCM DMA disabled, enabled normally, and
   under an artificial shared-SRAM DMA load. The slowdown curve and first
   missed deadline expose real contention headroom even without a bus counter.

`make bandwidth-budget` prints a repeatable lower-bound model split across
FLASH, ITCM, and shared SRAM. Its original 5 Msps/20:1-CIC profile with the
9 kHz adjacent-channel FIR accounts for 27.584, 23.848, and 20.768 decimal
MB/s respectively; it is not a measurement of the current 2 Msps preselected
live build. Hardware instruction fetches, cache-line fills, write buffering,
and bus arbitration are intentionally excluded and
must be measured with the board experiments above.

The primary optimization metric is then `(algorithmic bytes moved) / decoded
audio second`, constrained by zero DMA misses and worst-stage latency below its
real-time deadline. Reduce it in this order: remove full-buffer copies and
clears, fuse adjacent transforms/conversions, process I/Q together, tile hot
working sets into DTCM, keep traversal contiguous, narrow stored values only
where golden hashes permit it, and finally tune instruction scheduling on the
board. As one concrete pre-hardware reduction, the RF polyphase FIR now
accumulates I and Q in one loop. At 48 ksps and 39 taps this removes one
coefficient stream—about 3,744,000 coefficient bytes/s. Packing each historical
I/Q pair into one word also removes 1.872 million load instructions/s without
changing the 7.488 MB/s compulsory history bytes. The ADC interrupt writes
DDC output directly into the I/Q ring except at its boundary, eliminating at
least another 0.382 MB/s of staging traffic. The golden RF regression remains
sample-exact and checks adjacent-carrier rejection for each RF profile. ADC
DMA itself is 4 MB/s in the current 2 Msps live profile, or 10 MB/s in the
original 5 Msps profile (16-bit samples),
so it stays in shared SRAM rather than competing for DTCM.

The fused MSC demapper/deinterleaver removes a complete three-byte-cell FIFO
write and read—six bytes of avoidable SRAM traffic per MSC cell. Mode B/SO_3
contains 2,337 useful cells per 400 ms logical frame, so the full-frame path
formerly moved 35,055 avoidable bytes/s. Only cells after a logical boundary
inside the current OFDM symbol use the one-symbol tail buffer now.

The xHE-AAC PCM regression
decodes 20,813 access units through the CH32 wrapper and fixed 9+190 KiB FDK
arenas, then requires 85,250,048 interleaved samples at 48 kHz stereo and the
golden FNV-1a fingerprint `ea672b8f0a83bcbc`. This is the portable-arithmetic
V5F result; the host-optimized FDK build has a different bit-exact fingerprint.
The 14.8-minute decoded stream receives a complete structural arena audit every
256 access units (about 10.9 seconds of audio) as well as after teardown.
The test allocates the shared Core5/PCM block from that arena and measures a
194,208-byte total peak: 8,872 fast and 185,336 bulk, with no failures.
The fixture uses MPEG raw transport after configuration; a separate
three-layer DRM open/close check qualifies the production transport's arena
lifecycle.

## FDK versus FFmpeg xHE-AAC benchmark

The host benchmark feeds identical preloaded access units to the MCU-configured
fixed-point FDK decoder and FFmpeg's native AAC/USAC decoder. File I/O and
decoder construction are outside the timed interval, both decoders are
single-threaded, run order alternates, and the reported time is the median.
Build the smallest FFmpeg library configuration required by the harness, then
run the production compatibility check with:

```sh
make -C mcu-pilot/ch32h417 ffmpeg-xhe-minimal
make -C mcu-pilot/ch32h417 xhe-decoder-benchmark RUNS=5
```

The production Fraunhofer Sintel fixture is a deliberate compatibility gate.
With the native 24-band eSBR analysis bank and the 20-band MPS212 OTT renderer,
both decoders consume all 20,813 stereo/MPS access units and report 85,250,048
samples at 48 kHz. A three-run Apple Silicon measurement produced:

```text
FDK median:    3.717795s  238.9x realtime
FFmpeg median: 1.344345s  660.6x realtime
speed ratio:   FFmpeg 2.766x faster
```

This is playable audio, but not a bit-exact equivalence result. FDK produces
the golden PCM hash `ea672b8f0a83bcbc`; the current FFmpeg renderer produces
`86465de0db3a6922`. ACELP, TCX, FAC, the 24-to-64-band eSBR path, CLD/ICC/IPD
stereo matrices, decorrelation, downmix-gain normalization, and MPS transient
steering are all active. Across the complete 14.8-minute stream FFmpeg reports
peak 15,210 and RMS 1,192.58 versus FDK peak 16,515 and RMS 1,207.96, with no
clipping. The first 262,144 interleaved samples have aligned correlation 0.942
and fitted gain 0.932; later ten-second windows range from roughly 0.77 to 0.96. The
remaining mismatch is decoder-algorithm and delay parity, not missing audio
synthesis.

The shorter `xhe-pune-parity` target covers the receiver's actual 32 kHz mono,
4:1 eSBR profile using 49 AUs extracted from the checked-in 778 kHz IQ
recording:

```sh
make -C mcu-pilot/ch32h417 xhe-pune-parity
```

It passes Dream's complete seven-byte DRM type-9 configuration to FDK and the
equivalent canonical nine-byte AudioSpecificConfig to FFmpeg.  The FDK golden
hash is `8df14c2975496393`.  After the fixed decoder-delay offset of 416 samples,
the current FFmpeg output has 0.981 correlation and fitted gain 0.981 (14.24 dB
fitted error SNR).  This fixture specifically catches the two sign-sensitive
taps in the 16-band 4:1 eSBR analysis prototype: the incorrect prototype fell
to about 0.36 correlation.  Exact PCM equality is neither required nor expected
between FDK's fixed-point renderer and FFmpeg's floating-point renderer.

The benchmark enforces this as an audio-correctness gate rather than accepting
any non-empty output. After delay alignment, overall correlation must be at
least 0.90 and fitted gain must be within 0.80--1.20. For stereo MPS output,
the more stable mid signal must have at least 0.98 correlation and gain within
0.85--1.15, while decorrelated side energy must be within 3.5 dB. This catches
missing or badly scaled synthesis without incorrectly requiring independent
MPS decorrelators to emit sample-identical ambience.

The same complete fixture passes an AddressSanitizer and UndefinedBehaviorSanitizer
decode with no findings. It contains 104 MPS TSD frames, so that check exercises
the transient-steering path rather than only static stereo parameters.

For a stream supported by both decoders, convert any xHE-AAC MP4 into the same
raw fixture format and pass its configuration length:

```sh
python3 mcu-pilot/ch32h417/tools/prepare_xhe_benchmark_fixture.py \
  input.mp4 /tmp/xhe-control
make -C mcu-pilot/ch32h417 xhe-decoder-benchmark \
  XHE_RAW=/tmp/xhe-control.raw XHE_SIZES=/tmp/xhe-control.sizes \
  XHE_CONFIG_BYTES=7 XHE_FDK_HASH= RUNS=9
```

Set `FFMPEG_SCALAR=1` and use a separate `FFMPEG_BUILD` directory when building
a no-assembly FFmpeg control. FFmpeg's xHE path is floating-point only; its
AArch64 build also selects NEON AAC/SBR/FFT kernels. Consequently, an Apple
Silicon host result is useful for finding algorithms to study, but is not a
cycle prediction for the scalar RV32 V5F core. The benchmark compares FFmpeg
against the deliberately MCU-configured FDK build, not against a separately
host-tuned FDK build.

`XHE_BENCH_FDK_CONFIG_HEX` can inject an explicit FDK DRM AudioSpecificConfig.
For captures made before rejected packets were excluded, set
`XHE_BENCH_SKIP_AUS` to the known number of invalid leading access units (one
for the original Pune capture). The benchmark then requires every retained AU
to decode in both implementations and applies the same structure and waveform
gates as it does to MP4-derived fixtures. A decode error or failed similarity
gate stops the run before timings are collected.

The benchmark also has an opt-in corrupt-AU recovery mode.  It leaves the
normal golden test unchanged, but can truncate one AU or flip one encoded bit,
continue after the resulting error, and preserve frame alignment with silent
replacement PCM:

```sh
XHE_BENCH_CORRUPT_AU=30 \
XHE_BENCH_TRUNCATE_BYTES=64 \
XHE_BENCH_RECOVERY=1 \
XHE_BENCH_DUMP_PREFIX=/tmp/xhe-recovery \
build/native-profile/xhe-decoder-benchmark \
  ../assets/sintel_24kbps.raw ../assets/sintel_24kbps.sizes 1 24
```

For a bit mutation, use `XHE_BENCH_XOR_OFFSET` and
`XHE_BENCH_XOR_MASK` instead of `XHE_BENCH_TRUNCATE_BYTES`.  Recovery mode
implements the receiver policy: after FFmpeg rejects an AU it does not feed
dependent AUs to the decoder, and resumes at the next AU whose
`usacIndependencyFlag` is set.  FDK continues receiving the same AUs and makes
its own concealment decision.  The cross-decoder similarity gate is diagnostic
in this mode because the two concealment waveforms need not match; compare each
`-fdk.s16` or `-ffmpeg.s16` dump with a clean dump from the same decoder.
