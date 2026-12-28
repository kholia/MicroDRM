# CH32H417 reception diagnostics

Run these commands from the repository root. The scripts use Python 3,
pyserial, NumPy, and Matplotlib. Use the board's stable USB by-id path:
the CH32H417 and WCH-Link ttyACM numbers can swap after flashing.

## Raw PA3 ADC spectrum

```sh
make -j4 build-ch32h417-spectrum CH32_BUILD_DIR=/tmp/ch32-spectrum
wlink --speed high --chip CH32H41X flash --erase -a 0x08000000 /tmp/ch32-spectrum/dream-ch32h417-spectrum.bin
python3 mcu-pilot/stm32h743-spectrum/tools/capture_spectrum.py \
  --port /dev/serial/by-id/usb-wch.cn_CH32H417-if00 \
  --captures 12 --fft-size 16384 --min-khz 0 --max-khz 0 \
  --title 'CH32H417 PA3 raw ADC' --output /tmp/ch32-adc.png \
  --csv /tmp/ch32-adc.csv --save-npz /tmp/ch32-adc.npz
python3 mcu-pilot/ch32h417/tools/analyze_adc.py /tmp/ch32-adc.npz
```

`analyze_adc.py` reports ADC bias/rails and RF band levels. Use `--band
LOW:HIGH` (kHz, repeatable) for other channels. The mean bin level is the
arithmetic mean in dB, not an independent estimate of demodulated SNR.
Redraw a saved capture with `capture_spectrum.py --input-npz ...`.

## Continuous filtered IQ

The diagnostic uses the live V3F ADC/DDC, shared ring, and V5F channel filter.
It omits DREAM decoding and records sixty seconds of 48 ksps stereo S16 IQ.
Each block includes a sequence, RF tune, hardware fault flags, and CRC-32;
the host rejects missing/corrupt blocks or any hardware fault. Reset the
board before requesting another capture.

```sh
make -j4 build-ch32h417-iq-capture CH32_BUILD_DIR=/tmp/ch32-iq
wlink --speed high --chip CH32H41X flash --erase -a 0x08000000 /tmp/ch32-iq/dream-ch32h417-iq-capture.bin
python3 mcu-pilot/ch32h417/tools/capture_iq.py --output /tmp/ch32-iq.wav
python3 mcu-pilot/ch32h417/tools/analyze_iq.py /tmp/ch32-iq.wav \
  --output /tmp/ch32-iq.png --pilots
```

`analyze_iq.py` accepts multiple WAV paths to compare spectra and levels.
Its pilot probe approximates the mode-B frequency acquisition test, including
the opposite IQ orientation. It does not replace FAC/SDC CRC validation.

To replay through the embedded receiver on the host:

```sh
IQ_INPUT_USB=1 IQ_STATUS_TRACE=1 IQ_VALIDATE_EACH_STATUS=1 \
  make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg \
  BUILD_DIR=/tmp/ch32-host iq-wav-hash IQ_WAV=/tmp/ch32-iq.wav IQ_HEAP_KIB=300
```

`IQ_INPUT_USB=1` selects the live lower-edge IQ placement. Omit it for the
existing centered IQ fixtures. The replay exits nonzero when it produces no
audio; its status trace distinguishes no acquisition from FAC/SDC lock.

Compare channel estimators on identical recorded IQ with a larger host heap:

```sh
python3 mcu-pilot/ch32h417/tools/compare_estimators.py /tmp/ch32-iq.wav \
  --decoder /tmp/ch32-host/native-profile/iq-wav-hash \
  --output-dir /tmp/ch32-estimators
```

This saves five logs and `summary.json`. `IQ_CHANNEL_ESTIMATOR` selects
`linear`, `freq-wiener`, `time-wiener`, `wiener`, or `dft-wiener` in native profiling builds
only. Frame counts require `RX_OK`; FAC/SDC counts require a good CRC. These
are status reports, not independent frames. Failed replays are retained in
the summary and do not prevent the other estimators from being tested.
The live build uses **Wiener time and Wiener frequency interpolation**
(`wiener`). The 2026-10-26 sixty-second antenna recording
gave 18/0 good FAC/SDC reports with linear estimation and 88/47 with frequency
Wiener estimation. Neither produced PCM. Sharing the coefficient bank preserved
all 284 status reports exactly and reduced the frequency-Wiener host heap peak
from 285248 to 265472 bytes. Full time/frequency Wiener estimation recovered
the label `AIR 24X7  NEWS`, also without valid audio frames.

Time-Wiener filter phases repeat every scattered-pilot time interval. Keeping
one period of the phase table reduced the full-Wiener host heap peak from
299600 to 277984 bytes on this recording. All 284 status reports remained
identical. Replay now completes within the 296 KiB primary arena with no
allocation failures or allocator integrity errors. The full-Wiener firmware
also passes the ELF SRAM audit. This qualifies the exercised capture, not
every possible service configuration or successful audio decoding.

Native builds accept `IQ_ACQ_CENTER_HZ` and `IQ_ACQ_WIDTH_HZ` to test DREAM's
bounded acquisition search; live defaults remain a full search. For example,
`IQ_ACQ_CENTER_HZ=5000 IQ_ACQ_WIDTH_HZ=1000` tests the measured USB pilot
placement. `IQ_INPUT_CHANNEL=2` selects mixed real input for a desktop IF WAV;
omit it for normal IQ replay.

## Desktop DREAM reference input

Capture the virtual source already feeding desktop DREAM without retuning or
stopping its SDR application:

```sh
python3 mcu-pilot/ch32h417/tools/capture_desktop_input.py \
  --source Virtual0.monitor --seconds 30 --output /tmp/desktop-dream-input.wav
```

This is the desktop application's audio/IF, not raw Airspy RF IQ. Inspect the
input mode before replaying. For a real IF (identical left/right channels),
either use `IQ_INPUT_CHANNEL=2` in the native decoder or create analytic IQ:

```sh
python3 mcu-pilot/ch32h417/tools/real_if_to_iq.py \
  /tmp/desktop-dream-input.wav /tmp/desktop-dream-iq.wav
```

The converter preserves frequency placement by default, removes DC, and
only reduces gain if needed to avoid S16 clipping. `--shift-hz` explicitly
translates the analytic signal when a different IF placement is required.

Restore the receiver after a diagnostic capture:

```sh
make -j4 build-ch32h417 V3F_DDC=1 CH32_BUILD_DIR=/tmp/ch32-live
wlink --speed high --chip CH32H41X flash --erase -a 0x08000000 /tmp/ch32-live/dream-ch32h417-live.bin
python3 mcu-pilot/ch32h417/tools/monitor_live.py \
  --port /dev/serial/by-id/usb-wch.cn_CH32H417-if00 \
  --seconds 180 --log /tmp/ch32-live.log
```

## Live audio to WAV over USB

The live receiver includes a runtime capture switch, off at boot. Close the
serial monitor and run:

```sh
python3 mcu-pilot/ch32h417/tools/capture_audio.py \
  --output /tmp/ch32-audio.wav --seconds 30 --log /tmp/ch32-audio.log
```

The script enables capture, writes stereo signed 16-bit PCM to a WAV,
then disables capture. `--seconds 0` records until Ctrl-C; `--timeout` bounds
wall time including RF acquisition (default 180 seconds). `--port` overrides
the default stable CH32 by-id path. Ctrl-C finalizes the WAV and switches
capture off. Console DRM/EVENT lines are separated from binary PCM and saved
with `--log`; open the serial monitor again after capture exits.
The source rate is detected automatically: 32 kHz for FFmpeg and 48 kHz for
the FDK output profile. The WAV is recorded at that rate without resampling.

The audio commands are `~a` (on) and `~A` (off). All live console controls
require the prefix: `~s` or `~?` takes a snapshot, `~h` shows help, `~b`
replays boot events, `~c` clears a fault/reboots, `~n` selects the 9 kHz filter,
`~w` selects 12 kHz, and a prefixed digit adds a marker. Bare command letters
are ignored so echoed console words cannot reboot or retune the receiver.
The separate IQ/spectrum diagnostic images still use their own `c` request.
In `lock=`, `F/C/S/M` now require `RX_OK`, `?` means CRC/data error, and `-`
means absent; earlier versions printed letters for error states too.
Capture mirrors PCM before
the DAC sink, so output failures do not prevent USB recording. It includes
decoder concealment silence; a nonempty WAV does not prove valid audio.
The script reports its peak, nonzero samples, and missing USB frames.
`ucap=enabled/queued-frames/dropped-frames` appears in normal telemetry.

The firmware uses one owned 544-byte packet and never allocates capture
storage from the receiver heap. It yields when RF runway runs low or after
50 ms per PCM callback, keeping decoding ahead of capture. Each binary
`CH32AU01` packet has a sequence, stereo frame position, sample rate, flags,
and CRC-32. The host rejects transport corruption and fills explicit capture
gaps with zeros to preserve timing. START/END packets acknowledge toggles and
report trailing gaps. USB disconnection switches capture off.
Actual all-zero PCM bursts use a lossless silence-run packet, allowing
concealment output to be recorded without consuming audio-rate USB bandwidth.
These are counted as captured samples, separately from missing USB frames.

On 2026-10-27 the live FFmpeg receiver delivered 86016 stereo frames at
32 kHz (2.688 seconds), containing 137922 nonzero samples, peak 16383,
and no missing USB frames or rail samples. Both channels were identical,
as expected for the mono service. The WAV is saved in the repository root as
`ch32-usb-audio-20261027.wav`. The requested ten seconds did not complete:
AU/PCM counters stopped advancing while RF remained locked, and the host
saved the received prefix at timeout. The END acknowledgement and subsequent
`ucap=0/86016/0` confirmed capture was off. This verifies nonzero decoder
PCM transport, not continuous or perceptually verified programme audio.

Inspect a saved WAV and optionally generate its waveform:

```sh
python3 mcu-pilot/ch32h417/tools/analyze_usb_audio.py ch32-usb-audio-20261027.wav \
  --output /tmp/ch32-usb-audio-stats.json --plot /tmp/ch32-usb-audio.png
```

Run the cross-language packet/WAV checks with:

```sh
make -C mcu-pilot/ch32h417 BUILD_DIR=/tmp/ch32-usb-tests usb-audio-test
```

`make build-ch32h417-usb-audio-test CH32_BUILD_DIR=/tmp/ch32-usb-test`
also builds a separate `dream-ch32h417-usb-audio-test.bin` hardware fixture.
It consumes the real ADC/DDC stream while supplying a known 1 kHz stereo
triangle wave (right channel inverted) to the USB tap. It does not decode a
station. Restore `dream-ch32h417-live.bin` after using this fixture.

```sh
python3 mcu-pilot/ch32h417/tools/analyze_audio.py /tmp/ch32-audio.wav
# For a WAV recorded from the hardware test image:
python3 mcu-pilot/ch32h417/tools/analyze_audio.py /tmp/ch32-test.wav --test-tone
```

The 2026-10-26 hardware proof recorded five seconds at 32 kHz: all 160000
stereo frames matched the known waveform exactly, with zero USB gaps.
After capture, `ucap=0/160000/0`, RF faults, IQ restarts, DDC drops and
deadline misses were all zero. The normal receiver image was restored.

## Filter and precision analysis

```sh
python3 mcu-pilot/ch32h417/tools/design_rf_prefilter.py --output /tmp/ch32-filter.png
make -C mcu-pilot/ch32h417 BUILD_DIR=/tmp/ch32-q0 rf-ddc-probe RF_PROBE_FRACTION_BITS=0
make -C mcu-pilot/ch32h417 BUILD_DIR=/tmp/ch32-q2 rf-ddc-probe RF_PROBE_FRACTION_BITS=2
python3 mcu-pilot/ch32h417/tools/analyze_rf_precision.py \
  /tmp/ch32-q0/rf-ddc-probe.so /tmp/ch32-q2/rf-ddc-probe.so
make -C mcu-pilot/ch32h417 BUILD_DIR=/tmp/ch32-tests rf-ddc-test-2m-hp8
make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg V3F_DDC=1 \
  BUILD_DIR=/tmp/ch32-tests rf-ddc-split-test-hp8
```

The design script reproduces the Q15 taps and calculates white-noise folding
from all eight RF images. The precision comparison synthesizes a weak wanted
tone beside a stronger 792 kHz carrier. The RF regression checks weak-signal
precision, every RF alias, blocker rejection, and complete-path gain; the
split test checks sample-for-sample agreement between the two execution paths.

## Heap inspection

Read `__dream_heap_start` and `__dream_heap_end` from the exact flashed ELF
using its toolchain's `nm`. Dump that address range with `wlink dump`, then:

```sh
python3 mcu-pilot/ch32h417/tools/inspect_heap.py /tmp/ch32-heap.bin --base 0x20134260
```

The address is an example and changes with the image. This script checks the
RV32 allocator's 16-byte headers and reports the first corrupt block. Read
the dump only after capture has stopped; a running allocator can change while
the debugger is reading it.
Reset after debugger readback before checking reception. `wlink flash` does
not erase by default; the commands above and `make flash-ch32h417` explicitly
erase code flash so a diagnostic bootstrap cannot survive a receiver reflash.

PCM5102A has no discovery bus. Output DMA/format/stall errors disable the
PCM sink and increment dropped-sample accounting while RF reception continues.
`pout=disabled/error-mask` reports this independently of fatal RF/heap flags.
PCM underruns are recorded and restart the queue on the next write.

## ADC acquisition comparisons

The qualified ADC profile uses an unbuffered gain of one and sample mode 5
(3.5 cycles). `V3_DDC_ADC_SAMPLE_TIME=2 V3_DDC_ADC_BUFFERED=0` selects a
13.5-cycle diagnostic profile; adding `V3_DDC_ADC_BUFFERED=1` enables the
buffer. Pass these variables to the build/flash command. The sample interval
must be selected before calibration and retained for capture: changing it
after calibration produced incorrect DC readings in these tests. Calibrating
with the selected interval restored the expected midpoint near code 2060.
Neither longer-sample profile improved reception during the comparison;
the buffered profile did not acquire the station in its observation window.
The default remains sample mode 5 with the buffer disabled.

## Reception regression check, 2026-10-26

The exact earlier frequency-Wiener image was compared with the USB-capture
image. Their first 64 KiB V3F ADC/DDC images were byte-identical. Both showed
loss of acquisition and low ADC readings in this session, including after a
USB power cycle. The repeated standalone raw-ADC capture retained the AM peak
at 791.992 kHz but had a mean code of 151.50 and 30.49% exact-zero samples
(33.11% at or below code 16). The earlier working antenna capture had mean
2052.97 and no near-rail samples. This establishes clipping in the captured
input; it does not identify pin voltage versus ADC acquisition as its cause.

Artifacts are `/tmp/ch32-regression-redo-spectrum.npz` and its PNG/CSV, with
the comparison capture at `/tmp/ch32-new-antenna-20261026.npz`. The buffered
13.5-cycle ADC experiment also failed acquisition and was rejected. Frequency
Wiener remained enabled throughout these receiver comparisons.

The station went QRT before an on-air recovery could be verified. The board
was restored to `/tmp/ch32-freq-wiener-flashed.bin` (unbuffered ADC, frequency
Wiener, linear time interpolation; before USB WAV capture). Its SHA-256 is
`ad7fdbc4e5815f7f526c912d4c521943f3b62e70d5ca674acbfafb6479707384`.
The reception regression remains unresolved; absence of lock while QRT is
not a reception test. USB capture remains in the branch source.

Standalone DC probes were prepared and compile-checked with
`CH32_SPECTRUM_ADC_DC_PROBE=3` (PA3) or `17` (internal reference) on
`build-ch32h417-spectrum`. These use 512 samples at 10 ksps, a 13.33 MHz ADC
clock, long acquisition and a startup settling delay. Capture with
`--captures 4 --fft-size 512 --min-khz 0 --max-khz 0`. The default value `0` retains the normal 2 Msps
RF spectrum image. Restore the receiver image after a DC probe.

On 2026-10-27 both probe modes completed four CRC-checked captures. PA3
reported codes 0..32 (mean 2.59); the internal reference reported 1475..1479
(mean 1476.63, standard deviation 0.65). The user measured 1.63 V directly
at PA3. The live GPIO configuration was analog (`CFGLR=0x44440444`), regular
sequence selected channel 3 (`RSQR3=3`), alignment was right, and `AUX=8`.
An ADC register snapshot read `RDATAR=0x814` (2068); this snapshot and the
low DMA health windows came from different times.

`CAL_AUTO` was enabled (`CTLR2=0x180151`). It controls subtraction of the
calibration offset from conversion results, as documented in the ADC chapter
of the [WCH reference manual](https://ch32-riscv-ug.github.io/CH32H417/datasheet_en/CH32H417RM.PDF#page=211).
The diagnostic knob `V3_DDC_ADC_DISABLE_HW_CAL=1` disables that subtraction
after startup calibration; it does not run a second calibration. With the
same byte-identical V5F Wiener payload, ADC means stayed near 2070 during a
one-minute test. A subsequent control boot with correction enabled also
read near 2070, so this test has not established a reproducible cause or fix.
`V3_DDC_ADC_CAL_VOLTAGE=0` selects the manual's recommended 0.3 Vref
calibration reference; the unchanged default `1` retains 0.5 Vref. The 0.3
Vref image was built but not hardware-tested before USB disconnection.

Today's artifacts include `/tmp/ch32-20261027-pa3-slow.npz`,
`/tmp/ch32-20261027-vref-slow.npz`, `/tmp/ch32-20261027-hwcal-off.log`,
and `/tmp/ch32-20261027-hwcal-on-control.log`. Frame lock was not recovered
in these tests. ADC test results alone do not establish current on-air DRM
availability or reception quality.

The later 2026-10-27 comparison used a fresh sixty-second filtered capture
(`/tmp/ch32-20261027-frame-regression-iq.wav`). Every tested estimator failed
to acquire it in native replay, while the earlier recording still produced
valid FAC/SDC with the same decoder. Its approximate mode-B pilot score was
7.522 (no accepted batches), versus 9.248 and five accepted batches in the
earlier recording. Restricting acquisition to 5000 +/- 500 Hz did not recover
the fresh capture. No acquisition threshold was changed in live firmware.

Twelve raw captures (`/tmp/ch32-20261027-frame-regression-raw.npz`) measured
about 2 Msps, mean 2051.84, codes 1192..2867, with no near-rail samples. The
AM peak was correctly located at 791.992 kHz. Standard deviation was 239.84
codes, compared with 20.81 in the earlier raw antenna capture; this includes
low-frequency variation and is not a DRM SNR measurement. The user confirmed
Airspy + desktop DREAM was decoding at this time.

A thirty-second non-disruptive recording of `Virtual0.monitor` was saved as
`/tmp/ch32-20261027-desktop-dream-input.wav`. Its channels were identical real
IF. Native replay recovered frame-sync indications, but no valid FAC/SDC;
the analytic-IQ conversion gave the same CRC outcome. This reference does
not establish embedded decoder parity with desktop DREAM.

Wiener/Wiener was flashed and observed for one minute with zero RF faults,
IQ restarts or ADC overruns, but no frequency matches. Live frame lock and
valid decoded audio remain unresolved. A subsequent calibration-reference
comparison keeps the V5F decoder byte-identical; do not treat an unobserved
calibration boot as a reception fix.

During the 0.3 Vref calibration trial the board re-enumerated and resumed
with ADC means near 2062. Pilot matches returned at 4992 Hz and the receiver
reached service acquisition (about 4.6 dB reported SNR). The reset/input
state changed during this comparison, so it does not isolate calibration
reference as the cause. Payload processing then triggered IQ overrun
(`0x80`), followed by heap integrity fault (`0x100`); audio was not recovered.
The follow-up log is `/tmp/ch32-20261027-wiener-cal03-followup.log`.

A subsequent IQ capture was interrupted at 8.544 seconds by USB
disconnection. `/tmp/ch32-20261027-recovered-iq.wav` contains only that prefix;
it did not receive the clean end marker and is not a qualified sixty-second
fixture. The full-Wiener receiver was restored afterward. This calibration
trial used `V3_DDC_ADC_CAL_VOLTAGE=0`; the subsequent timing-corrected image
uses the source default `1` (original 0.5 Vref) to isolate the timing change.

The user subsequently clarified that hand contact with the antenna is needed
for reception and changed during these tests. RF level, interference, and
ADC-window comparisons above therefore do not isolate a firmware regression.
A fixed antenna/contact condition is needed for the next live comparison.

The live ADC initialization also had a separate documented timing defect:
calibration used 3.5 sampling cycles at 13.33 MHz (0.263 us), below the
manual's 1 us minimum. The V3F, monolithic, and spectrum paths now calibrate
using 239.5 cycles in the slow sampling bank after a 100 us ADON settling
delay, then restore the normal 3.5-cycle RF sampling setting before enabling
the 2 Msps timer. This corrects the calibration sequence; it is not evidence
that calibration caused the observed hand-dependent reception changes.
See [WCH RM 11.2.2](https://ch32-riscv-ug.github.io/CH32H417/datasheet_en/CH32H417RM.PDF#page=193).

The timing-corrected live image was flashed with Wiener/Wiener, the original
0.5 Vref calibration reference, and guarded console commands. Initial ADC
windows still averaged about 259 codes, and the corrected lock display
showed CRC/data errors rather than confirmed frame lock. Thus the calibration
timing correction has not resolved the input/lock issue. The log is
`/tmp/ch32-20261027-corrected-calibration-live.log`; a steady-antenna reception
check is still pending.

## Same-boot ADC bias investigation

With a 3.3 V reference, a measured PA3 bias of 1.65 V should produce about
2048 codes. A mean near 261 is incompatible with that voltage and must not
be attributed to ordinary RF fading or antenna coupling. The intermittent
low-code failure has not yet been isolated or fixed.

The spectrum diagnostic can compare ADC settings without recalibrating or
resetting between cases:

```sh
make -j4 build-ch32h417-spectrum CH32_BUILD_DIR=/tmp/ch32-adc-probe \
  CH32_SPECTRUM_ADC_DC_PROBE=3 CH32_SPECTRUM_ADC_CAL_COMPARE=3
wlink --speed high --chip CH32H41X flash --erase -a 0x08000000 \
  /tmp/ch32-adc-probe/dream-ch32h417-spectrum.bin
python3 mcu-pilot/ch32h417/tools/probe_adc_offset.py --rate --captures 24 \
  --output /tmp/ch32-adc-probe.npz
```

Mode `1` with no script mode flag compares PA3 and VREFINT correction off/on.
Mode `2` with `--timing` compares ADC clock/acquisition/buffering at 10 ksps.
Mode `3` with `--rate` compares 10 ksps and 2 Msps at the same ADC clock,
including 3.5/13.5-cycle acquisition and buffering. The buffered 3.5-cycle
case is a diagnostic negative control below the documented 7.5-cycle buffer
minimum; it is not a qualified RF setting. Replay saved results using
`probe_adc_offset.py --input-npz FILE`. NPZ files retain raw samples and
framing metadata; the companion JSON contains the labelled measurements.
Slow frames in rate-comparison NPZ files are padded, and the analyzer uses
each frame's declared sample count rather than including the padding.

An initial probe had TSVREFE enabled during all tests. WCH RM 11.3.2 states
that this forces the input buffer on even when BUFEN is cleared, and that
it must be enabled after calibration. Those early captures cannot establish
unbuffered behavior. The corrected probe enables VREFINT only after
calibration and disables TSVREFE during every PA3 case.

The corrected 24-frame run (`/tmp/ch32-adc-rate-corrected.npz`) measured
2054.37..2055.86 means for unbuffered PA3 at 2 Msps and 2047.87..2048.44 for
buffered cases. Correction on/off changed the unbuffered 13.5-cycle mean by
about 0.03 codes. This test did not reproduce the 261-code failure. Earlier
captures named `ch32-adc-offset-paired`, `ch32-adc-timing-paired`, and
`ch32-adc-rate-paired` predate the TSVREFE correction.

The split receiver was restored with Wiener/Wiener, unbuffered 3.5-cycle
sampling, hardware correction enabled, and the original calibration
reference. Its ADC mean held at 2067..2068 over 45 seconds; a subsequent
startup read about 2069. This establishes correct conversion in those runs,
not the cause of the earlier low reading. V3F now retains the immediate
post-calibration RDATAR in `dream_v3_adc_calibration_code` for debugger
inspection; the observed code was `1`. Determine its address from the
current V3F ELF, since it is not part of the shared-memory ABI.


Rebase audit and mono decoder checks (2026-10-27)
------------------------------------------------

The FFmpeg reflog comparison uses `b183ac1100` (before the October 22 rebase)
against the current DRM branch. Patch `0008-restore-rebased-drm-decoding.patch`
retains the branch's 8:3/4:1 renderers, guards mono second-channel writes, and
preserves the completed 24-band MPS212 output instead of duplicating downmix.
ASan/UBSan also identified the second-channel noise-index reset, now guarded.

The MCU regression runs the real mono-profile decoder on all 49 recorded Pune
access units (200704 mono samples at 32 kHz):

```sh
make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg \
  BUILD_DIR=/tmp/ch32-codec-test ffmpeg-drm-test
UBSAN_OPTIONS=halt_on_error=1 make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg \
  BUILD_DIR=/tmp/ch32-codec-test ffmpeg-drm-test-sanitize
```

The sanitizer target builds both codec libraries and the test with ASan/UBSan.
LeakSanitizer requires an environment where ptrace is permitted.
The firmware additionally compiles `ffmpeg_mcu_layout_test.c` against the
implementation and target configuration: AAC private context 33280 bytes,
extended mono channel 60320 bytes, SBR working state 168336 bytes. The original temporary probe accidentally included an unrelated `/tmp/config.h`;
the checked build uses the actual target configuration and implementation.

Live diagnosis after the format repair found `avcodec_open2` returning `-12`
(ENOMEM) and a failed 4096-byte request from
`ff_tx_fft_inplace_small_init_float_c`. Patch
`0009-compact-mcu-fft-plans.patch` allocates two child transform contexts per
node for the scalar mono MCU profile, rather than reserving four complete
contexts. It keeps factor-table/dispatch limits unchanged and checks the
child-context bound before initialization. Cleanup uses the same bound.
The FFT execution path, both Wiener interpolators, RF filters and 296 KiB
receiver heap remain unchanged. The recorded Pune float PCM is bit-identical
before/after (`702fa9924c6b8648` on this host).

An earlier experiment selected FFmpeg's cycle-based in-place FFT. It passed
host PCM/sanitizer checks but stalled at startup on hardware, so it was
withdrawn. The compact-plan patch retains the previous fast FFT implementation.
Hardware reception validation is recorded separately below.

`EVENT aac stage=7 error=-12 alloc=4096 caller=...` now reports codec-open
failure and the FFmpeg allocation call site over USB. `hfail=` also populates
its existing request/caller fields from the allocator, rather than displaying
zeros when `dh` already reports allocation failures. Stage zero is the initial/success state; audio correctness still requires
valid AUs and nonzero PCM.

The outer make wrapper also needs an explicit archive recipe: the recursive
FFmpeg build can update an archive after the parent make has cached its old
mtime. Without refreshing that target, the same invocation can package an
old ELF even though it compiled the repaired library. Both target and native
archive rules now refresh their mtimes after the build stamp. Verify archive/ELF mtimes and the actual implementation in the final ELF
before qualifying a codec change on hardware.

The real artifact dependency check is saved as:

```sh
python3 mcu-pilot/ch32h417/tools/check_ffmpeg_relink.py \
  --build-dir /tmp/ch32-split-alias17 --log /tmp/ch32-relink-check.log
```

Run it after building the receiver and while no flash operation is reading
its binary. It checks an unchanged build, forces a codec-stamp update, and
verifies that the ELF relinks immediately while binary content stays identical.


Split codec plan bank
---------------------

The compact two-child plans alone still failed a 4096-byte allocation on RF
(`EVENT aac stage=7 error=-12`), with good FAC/SDC and no valid audio AUs.
The split layout now recovers a separate 4 KiB allocation at
`0x20106600..0x20107600`. The unchanged 8 KiB V3F IQ ring moves down 256 bytes;
its control block uses the first half of the former 256-byte reservation and
ISR scratch/breadcrumbs use the second half. V3F data fits its new 4 KiB bank.
The relocated calibration/IRQ breadcrumbs are initialized explicitly.
Protocol version 9 prevents a stale V3F layout from being consumed by V5F.

Three independent 512-byte allocations use the otherwise empty DTCM tail
following PCM storage. These dedicated buffers do not alias PCM, IQ, decoder
state or each other. The 296 KiB primary heap and the 24/2 KiB V5F/V3F stacks
are unchanged. Linker bounds protect every bank. Native codec/sanitizer tests
cover codec compatibility; these board-only placements require a live run.


V5F debugger capture
--------------------

`wlink regs` selects V3F by default. To read the receiver core instead, use:

```sh
python3 mcu-pilot/ch32h417/tools/probe_harts.py --output /tmp/ch32-harts.json
```

The script explicitly selects harts 0/1, reads their registers, and resumes
both in a finally block. It uses the installed libusb shared library through
ctypes. An optional `--read-address 0x... --words N` reads V5F memory, and
`--stack-words 64 --delay-seconds 8` captures a timed stack after reset. It
preserves scratch registers used for memory reads. Debugger attachment
interrupts live capture; reset the receiver afterwards. Never run it during
programming. Allocator/debug symbol addresses must come from the current ELF.
The V5F record includes all general registers. `--heap START END` walks the
RV32 allocator headers and saves the first damaged header with nearby words;
the console prints only the last header, while the JSON retains the walk.

The timed capture `/tmp/ch32-audio-rebase-v5-panic.json` caught a V5F breakpoint
in `allocation_panic`, with a 2448-byte C++ allocation failing at
`CReceiverModul<unsigned char, unsigned char>::Init` during MSC demultiplexing.
The primary heap held 299408 bytes. The local-only CH32 build now demultiplexes
directly into `MSCUseBuf`, eliminating the second complete MSC transfer copy;
RSCI builds retain their fan-out. Selected audio, selected data/Journaline and
stream-zero fallback keep the same consumers and frame sizes.

The static allocation adapter now supports realloc: shrinking keeps the
buffer, growth copies to ordinary heap storage, failed growth preserves the
old buffer, and size zero releases its claim. Allocator tests cover these
cases and reject invalid frees/heap corruption.

The saved sixty-second RF replay retained all 284 status records exactly after
the direct MSC handoff. Host primary-heap peak fell from 277984 to 275120 bytes,
with zero allocation failures and clean allocator integrity. This weak RF
recording still produced no PCM in either version; it validates unchanged
acquisition/channel-decoding behavior, not live audio success.


Live audio milestone and burst scheduling
----------------------------------------

The direct-MSC firmware reached `lock=AFCSM` at SNR 10.97 dB with
`aud=4/1/3/2/24576/0`: two correct AUs, no allocation failures or invalid frees.
The first audio burst then exhausted the IQ runway (`fault=0x80`, followed by
ADC-stall `0x100`). Log: `/tmp/ch32-audio-rebase-direct-msc-live.log`.

Audio is now admitted only when the combined V3F/V5F IQ backlog is at most
512 pairs. This allows input processing to recover the runway after an MSC
FEC burst before attempting all AUs in a logical audio frame. The hook is
weak for native/offline builds. It preserves every AU, the RF filters, both
Wiener interpolators and all queue capacities. The PCM sink's existing
emergency return still protects RF while DAC buffers are full. Continuous
reception must be checked separately; the brief M milestone alone is not a
successful sustained-audio test.


AU scheduling regression
------------------------

The full-superframe admission gate alone held M for 41 correct AUs but later
overran on a longer burst (`/tmp/ch32-audio-rebase-audio-runway-live.log`). The
CH32 FFmpeg path now retains the parsed frame/AU cursor in its existing decoder
object and processes at most one AU per receiver process cycle. Pending AUs
resume without consuming another logical frame; input and demodulation run
between decodes. Initialization also gets a separate cycle, leaving the first
AU queued until RF backlog has recovered. Reconfiguration and acquisition cancel old pending work.
No job queue, task, AU copy or additional heap allocation is introduced.

```sh
python3 mcu-pilot/ch32h417/tools/run_audio_slice_test.py \
  --build-dir /tmp/ch32-acq-host
UBSAN_OPTIONS=halt_on_error=1 python3 mcu-pilot/ch32h417/tools/run_audio_slice_test.py \
  --build-dir /tmp/ch32-acq-host --sanitize
```

The test links the real AudioSourceDecoder scheduler with a deterministic
three-AU superframe and codec. It checks one AU per cycle, no same-cycle double
execution, AU order, exact PCM sample count, empty-input pending drain, and
cancellation on configuration/acquisition changes. The sanitizer option
instruments the scheduler translation unit and test; other receiver objects
retain their existing native-build instrumentation.

Static-buffer codec regression
------------------------------

`run_ffmpeg_adapter_test.py` replays the recorded 49 Pune AUs through the
actual MCU adapter, including the reusable packet, limiter and static
channel/frame/FFT allocation hooks. It closes and reopens the codec three
times. The host still uses its own pointer layout; firmware layout assertions
and the linker remain authoritative for board RAM addresses.

```sh
UBSAN_OPTIONS=halt_on_error=1 python3 mcu-pilot/ch32h417/tools/run_ffmpeg_adapter_test.py \
  --build-dir /tmp/ch32-acq-host \
  --ffmpeg-build-dir /tmp/ch32-rebase-sanitize/ffmpeg-host-sanitize --sanitize
```

This test reproduced an invalid free in the real adapter: FFmpeg destroys the
channel before its frame pool, while the borrowed plane is inside the static
channel arena. The free hook now recognizes that static address after the
channel claim is released. Three sanitized passes each decoded 49 AUs and
200704 mono samples with peak 1411, without sanitizer errors. This repairs
that cleanup boundary; the separate live heap-corruption/overrun failure
still requires board diagnosis.

The corrected timing probe measured initialization at 23248459 V5F cycles
(58.12 ms at 400 MHz), with 146 ADC blocks and 145 drain interrupts advancing.
The queue grew from 76 to 2860 pairs, with 20 more pending across cores and
no fault at the end of that call. Later fault snapshots caught damaged heap
metadata during cleanup. The first-corruption diagnostic freezes at a failed
heap checkpoint before cleanup; `dream_ch32_heap_debug` stores checkpoint,
integrity bits, caller and cycle count. It is a diagnostic image, not a
successful sustained-audio validation.

USB audio continuity check, 2026-10-27
------------------------------------

The live receiver now consumes complete FAC blocks despite RF-backlog deferral:
their frame ID is needed by the next OFDM frame. Deferring them caused repeated
MSC frame-ID resets even while AFCSM stayed locked. Completed MSC input is a
borrowed deinterleaver row, so every earlier scheduling gate must also allow that
row to be consumed before another symbol can reuse it.

The audio handoff uses one logical-frame buffer, not a FIFO. If its consumer
falls behind, the producer now explicitly replaces the unread frame, increments
`aov`, and resets the retained xHE byte-stream join before parsing the next
frame. Pending, already parsed AUs still finish in order. This prevents a growing
fill count from replaying overwritten data. `msc` contains deinterleaver frames,
resets, push/symbol/frame/cell resets, MLC frames, demux frames, pending audio
bits and required audio bits, in that order.

No DAC is connected on this setup. `PCM_OUTPUT=0` skips I2S/DMA initialization;
the pre-DAC USB PCM tap remains enabled on demand. `pout=1/00000000` then means
intentional output disable, and the PCM dropped-sample count represents samples
not sent to that disabled physical output. It does not mean USB capture loss.
The default `PCM_OUTPUT=1` retains the physical output path.

The original two-pass MSC build delivered 27.264 seconds of PCM over a 34.1272
second ADC-clock interval while capturing, replacing 17 unread audio frames.
Reducing MSC to one pass (`MSC_ITERATIONS=0`) produced 27.264 seconds over a
27.3204 second interval: 99.79% coverage, 68/68 valid audio superframes, zero
input replacements, zero USB gaps and zero IQ restarts. The complete WAV was
30 seconds, 32 kHz stereo S16 with identical mono channels, peak 7964 and no
clipped samples. This verifies clock coverage and valid PCM, not perfect decoding
of every AU. One pass can reduce coding gain on weaker RF; the default remains
`MSC_ITERATIONS=1` (two passes). Both Wiener interpolators and all RF filters
remain enabled. The conservative 512-pair audio admission threshold is retained;
a 4096-pair experiment caused FEC-time IQ overruns and was reverted.

Build and capture:

```sh
make -j4 build-ch32h417 V3F_DDC=1 PCM_OUTPUT=0 MSC_ITERATIONS=0 \
  CH32_BUILD_DIR=/tmp/ch32-split-alias17 \
  V3_DDC_EXTRA_CFLAGS='-DDREAM_CH32_RF_FIR_HALFWORD_LOADS=1 -DDREAM_CH32_RF_FIR_UNROLL2=1'
wlink --speed medium --chip CH32H41X flash --erase -a 0x08000000 \
  /tmp/ch32-split-alias17/dream-ch32h417-live.bin
python3 mcu-pilot/ch32h417/tools/capture_audio.py \
  --port /dev/serial/by-id/usb-wch.cn_CH32H417-if00 \
  --output ch32-audio.wav --seconds 30 --timeout 50 --log ch32-audio.log
python3 mcu-pilot/ch32h417/tools/analyze_audio_continuity.py ch32-audio.log
python3 mcu-pilot/ch32h417/tools/analyze_usb_audio.py ch32-audio.wav
```

`analyze_audio_continuity.py` compares PCM duration against completed ADC banks,
so an uninterrupted USB packet sequence cannot conceal missing source audio.
The guarded `~p` console command snapshots stage timings; `monitor_live.py
--profile` requests it while monitoring. Stage totals include nested counters:
do not add channel-estimator or FEC substages to their enclosing totals.

Regression:

```sh
python3 mcu-pilot/ch32h417/tools/run_msc_borrowed_row_test.py \
  --build-dir /tmp/ch32-acq-host --sanitize
```

This links the actual receiver, FEC and audio scheduler. It checks the FAC
deadline, borrowed-row consumption through all three backlog gates, empty-input
deferral, and bounded pending audio after consecutive decoded MSC frames. An
earlier receiver fails the same test when a complete FAC block is deferred.

A further 60-second WAV had zero transport gaps, zero input overwrites and
zero IQ restarts. Its status interval contained 144/145 valid superframes and
57.6 seconds of PCM over 58.046 seconds of RF: one bad directory omitted about
400 ms. The CH32 FFmpeg path now uses the existing bounded, faded-silence
concealment for exactly that missing logical-frame duration. The audio-slice
regression verifies 25,600 stereo samples at 32 kHz without invoking the codec
for an untrusted AU count, and without producing a second replacement on an
empty-input cycle. This keeps clock continuity during RF errors; it cannot
recover the missing programme content.

Final flashed image: 969416 bytes, SHA-256
`c4584588b9cc165e8ba01806bef47695921e908f3c31d0191c23794d7b8fb112`.
The exact image produced `ch32-usb-audio-final-20261027.wav`: 30 seconds at
32 kHz, peak 5571, no clipping or USB gaps. Its measured status interval gave
27.168 seconds of PCM over 27.2988 seconds of RF (99.52%, including AU-boundary
timing), 66/68 valid superframes, zero input overwrites and zero IQ restarts.
The two bad directories were concealed rather than omitted. RF/codec errors
still affect programme quality; realtime sample delivery is not an error-free
audio claim. One initial capture attempt was interrupted by USB re-enumeration;
the stable retry supplied this WAV. The board reported `boot=1`; that flag
records a watchdog-reset boot, and no further restart occurred during the
measured interval. Cold-start/reset reliability was not established by this
capture.

Direct USB playback uses the same framed PCM parser and CRC/sequence checks:

```sh
python3 mcu-pilot/ch32h417/tools/play_audio.py
# Optional host audio backend/output selection:
python3 mcu-pilot/ch32h417/tools/play_audio.py --player aplay --device pulse
python3 mcu-pilot/ch32h417/tools/play_audio.py --player ffplay
```

The default receiver path is `/dev/serial/by-id/usb-wch.cn_CH32H417-if00`;
`--port /dev/ttyACM1` also works when that is the receiver. Close other serial
monitors first. The script sends `~a` to enable PCM and `~A` on exit; Ctrl-C
stops playback. It pipes stereo S16 PCM directly to the selected player without
a WAV file. `--seconds 30` limits PCM duration; `--timeout 120` limits wall time
including acquisition. `--log audio-live.log` saves concurrent diagnostics.
USB losses are replaced with silence and counted. A separate writer thread
keeps audio-device pacing out of USB reads; bounded buffering discards old audio
if the player stalls, with a separate dropped-frame counter. Reception and
codec errors still affect programme quality.

The experimental `WIDE_DRM=1` build and `replay_gqrx.py` are separate from the
qualified 9 kHz receiver. The 2026-10-27 GQRX recording uses 912000 complex
float32 samples/s, little endian, tuned to the 778 kHz lower edge. Replay it:

```sh
python3 mcu-pilot/ch32h417/tools/replay_gqrx.py \
  ~/gqrx_20261027_102636_778000_912000_fc.raw \
  --ffmpeg-build /tmp/ch32-acq-host/ffmpeg-host \
  --output ch32-18k-air-news-full-host-20261027.wav
```

This retains converted IQ, raw PCM, WAV, log and JSON statistics beside the
output. The host oracle requires the local FFmpeg DRM patches, including
`0010-usac-explicit-rate-and-4to1-frame-length.patch` and
`0011-usac-quad-rate-sbr-band-tables.patch`; the latter adds 38.4 kHz handling
while retaining the established 32 kHz band tables. The 32 kHz codec regression
still decodes all 49 fixture AUs. The new mono output conversion filters
38.4 kHz PCM before downsampling to 32 kHz; its filter and streaming phase have
ASan/UBSan regressions.

The recorded 18 kHz transmission is Mode A, long interleaving, 16-QAM MSC.
Services 0 (AIR 24X7 NEWS) and 2 (VBS) signal 38.4 kHz mono xHE-AAC; service 1
is 32 kHz stereo and is outside this MCU mono codec profile. The 60-second
host replay gives 104/104 valid audio superframes, 311/389 decoded AUs and
41.4933 seconds of 32 kHz stereo PCM (mono duplicated). Peak is 1520, with
631664 nonzero interleaved samples. Codec concealment/errors remain; this is
not a claim of continuous clean programme audio. Compact delayed FFT storage
and selected-stream-only demultiplexing preserve that replay's exact PCM hash
`152083b0cefa4947`, with the primary host heap peak reduced from 369984 to
339968 bytes. Full receiver/codec ASan/UBSan replay also completes with that
hash and no reported memory errors.

**18 kHz is not hardware-qualified.** MCU USB replay first failed an 81960-byte
interleaver allocation. Reserving it early removes that particular failure,
but a later 3641-byte allocation still fails. The remaining live-memory and
fragmentation budget needs work. The 24 KiB stack and original primary heap
have been retained. Live 9 kHz reception is the current priority; use
`WIDE_DRM=0` for it.

Live 9 kHz playback retest after the antenna was repositioned (2026-10-27,
17:18 IST): the optimized one-pass image (`MSC_ITERATIONS=0`, `PCM_OUTPUT=0`,
`V3F_DDC=1`, `WIDE_DRM=0`) delivered 30.00 seconds directly to `aplay -D pulse`.
It contained 1743652 nonzero interleaved samples, peak 16383, with zero USB gap
frames and zero host playback drops. The final sampled report had `AFCSM`,
SNR 9.70 dB, 66/68 valid audio superframes, zero IQ restarts, zero audio-input
overwrites and no heap/firmware faults. Some RF/codec errors remain.
The prior two-pass run recorded four audio-input overwrites; RF strength also
changed between runs, so this is not a controlled comparison of FEC quality.
One pass is restored on the board. Firmware: 971000 bytes, SHA-256
`4a72f5248c65ba4d132f994de5214d270b93fa377abde253214bb51c40ce44e4`.
Diagnostics, playback counters and JSON are saved in the repository root as
`ch32-9k-one-pass-better-antenna-20261027.log`, its `.json` companion, and
`ch32-9k-one-pass-better-antenna-playback-20261027.txt`.
