# Native USB-C and IQ-to-PCM fixture

This temporary image tests the CH32H417QEU board's P1 USB-C USBFS connection, not the
WCH-LinkE virtual UART. V3F enters STOP after launching a small V5F CDC
device; binary bytes
written to its newly enumerated CDC port are echoed through the same USB
controller. The full IQ recording stays on the host. A separate `iq-fixture`
image in `../ch32h417` runs Dream/FDK on V5F and hashes decoded PCM instead
of playing it; it receives the WAV's IQ payload in bounded USB packets.

Build with `make -C mcu-pilot/ch32h417-usb-fixture`. Flash the combined binary
at `0x08000000` via WCH-LinkE. `wlink flash` starts the image; do **not** issue
an extra `wlink resume` afterward, as that disrupted USB enumeration in our
on-board tests. Identify the new port by USB VID:PID `1a86:fe0c` from the WCH SDK
example; `/dev/ttyACM0` (`1a86:8010`) is the debug probe and must not be
used. P1's USB data pair is PA11/PA12. The PDF contains several package
variants; its H417QEU page is the relevant one. The example VID:PID is only
for local bring-up, not a product ID.

The local build wraps the SDK USB handler with `interrupt("machine")` because
the installed upstream GCC does not recognize WCH's `WCH-Interrupt-fast`
attribute. The SDK source remains untouched. On the
Aspire host, the P1 connection enumerated as `/dev/ttyACM1` and passed a
4,096-byte binary loopback; use `/dev/serial/by-path/` to identify it rather
than assuming its ACM number is stable.

For IQ-to-PCM, build `make -C mcu-pilot/ch32h417 iq-fixture` with
`CROSS_COMPILE=riscv64-unknown-elf-` if that is the installed toolchain.
Flash `mcu-pilot/ch32h417/build/dream-ch32h417-iq-fixture.bin` at
`0x08000000`. From this directory, run:

```sh
python3 tools/stream_iq.py /dev/ttyACM1 \
  ../../android-app/audio_778000Hz_11-31-57_06-09-2026.wav
```

The host needs `pyserial`. The script checks the firmware backend, result code,
PCM sample count/rate, 64-bit FNV-1a hash, and allocator integrity against the
matching native host oracle. Generate the FDK oracle with
`make -C mcu-pilot/ch32h417 iq-wav-hash`. The short `xhe-pune-parity`
compressed-AU hash is **not** an IQ-to-PCM hash and must not be substituted.

For the experimental FFmpeg backend, build
`make -C mcu-pilot/ch32h417 iq-fixture-ffmpeg CROSS_COMPILE=riscv64-unknown-elf-`
and flash `mcu-pilot/ch32h417/build-ffmpeg/dream-ch32h417-iq-fixture.bin`.
Generate its separate oracle with
`make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg iq-wav-hash`.
For the current Pune WAV, that host run reports 3,866,624 stereo PCM samples
at 32 kHz and hash `943ff84aeeb827ff`; invoke the streamer with
`--backend ffmpeg --expect-samples 3866624 --expect-rate 32000
--expect-hash 943ff84aeeb827ff`. This is a **provisional regression oracle**,
not proof of correct audio: the host FFmpeg path reports unsupported eSBR
analysis geometry on portions of this recording and differs from FDK's
5,443,584 samples at 48 kHz. The streamer rejects a firmware-backend mismatch.

On an eight-second Pune prefix, the V5F image and host agree on 98,304
stereo PCM samples, 32 kHz, and eight correct audio access units; no allocator
failure or integrity fault was observed. Exact PCM hashes differ
(`c8d2916f196c6fe7` on V5F versus `4c291a1a88148c27` on the host):
the first 16-sample nonzero prefix already contains a one-LSB difference.
This is functional decode evidence, **not** a bit-exact regression pass.
Use `--no-compare` for a longer board run while this numerical difference is
being investigated; it still requires a clean decoder result and allocator.
The full Pune board run produced 3,866,624 PCM samples at 32 kHz with
434/472 correct AUs, peak 298,496 bytes of general-heap usage, zero failed
allocations, and clean allocator integrity. Its hash was `edafb4b1d3ddf427`,
while the host produced 435/472 correct AUs and `943ff84aeeb827ff`.
The different AU count and earlier one-LSB PCM differences mean exact
whole-file parity remains open. The offline fixture is not a real-time
performance measurement.

After removing the unused mono-profile Parametric Stereo table and moving
8 KiB of generated tables into ITCM, a fresh 10-second replay on CH32H417
completed with `result=0`, 25/28 correct AUs, 229,376 interleaved PCM samples,
198,526 nonzero samples, peak 8,482, 32 kHz stereo, no allocation failures,
and clean integrity. The host oracle agreed on **every one of those counts**;
its PCM hash was `51fa6fd967dcee63`, while the board hash was
`93b97aecdffea023`. This supports functional parity on the short replay, not
sample-exact parity. Neither run proves live ADC/I2S timing.

The 10-second V5F and host PCM dumps can now be compared directly with
`python3 ../ch32h417/tools/compare_pcm_s16.py HOST.s16 BOARD.s16 --max-error 3`.
For the first 229,376 interleaved samples, 98.764% differ by no more than
one S16 LSB; the largest error is three LSB, RMS error is 0.523 LSB, and
error-to-signal ratio is 72.96 dB. The hash mismatch is therefore small
numerical non-bit-exactness on this prefix, not a frame-count or gross-audio
mismatch. Exact sample parity and the full-Pune AU difference remain open.

The initial uncached result was not a fair measure of V5F throughput. The
physical CH32H417QEU V5F at the reported 400 MHz took 19.272 times the
available realtime cycle budget to process the 10-second 48-ksps IQ prefix,
after subtracting measured USB receive waits and USB output time. This is
**negative 1,827% fixture-only headroom**; it excludes ADC, RF DDC, and I2S.
A separate warm 5-Msps DDC benchmark processed 256 two-thousand-sample
blocks in 4.939 seconds of host wall time, although those samples represent
only 0.1024 seconds of RF input: 45.298 times its cycle deadline. The cycle
counter and wall clock agree to within roughly 6%, so the failure is not a
counter-wrap illusion. The DDC benchmark uses synthetic ADC data and runs
while USB is attached; it is a throughput diagnostic, not an RF validation.
After configuring the 32 KiB hardware I-cache from the RAM-resident startup
routine, with the V5F flash partition marked cacheable, the same physical
board and IQ prefix completed at **0.679 times realtime compute**: 32.1%
fixture-only decoder headroom, with the identical 229,376-sample PCM hash
`93b97aecdffea023` and clean allocator integrity. The DDC benchmark fell
to **5.028 times its 5-Msps deadline**, so the combined receiver remains
non-realtime. These are separate measurements; the simple sum is about
5.707 times realtime and omits live ADC/I2S contention.

The next board run removed steady-state RF-DDC flash-data reads. The 1 KiB
packed first-quadrant oscillator and both channel FIRs (1,216 bytes total)
are copied once into DTCM; the 1,872-byte polyphase FIR is copied into shared
SRAM. All four oscillator quadrants reproduce the original 1,024 packed
entries exactly, and the 5-Msps/4-Msps host IQ tests retain their original
sample hashes. On the same 400 MHz board, the 256-block DDC benchmark fell
from about 804,495 to **114,438 cycles per 2,000 ADC samples** (7.03x faster;
0.715 of a 5-Msps core; maximum block 116,158 cycles). A full Pune WAV replay
still returned `result=0`, the unchanged 3,866,624-sample PCM hash
`edafb4b1d3ddf427`, no allocator failure, and clean integrity. That longer
replay consumed 0.974 of a core for the fixture decoder; adding the separate
DDC benchmark gives **1.689x realtime compute**, still before live ADC/I2S
contention. This is a major DDC gain, not yet a real-time single-core result.
The STM32H743 live `cpu=busy/headroom` field is a sum of DREAM stage timers
over an ADC-derived interval, not this fixture's separately timed decoder plus
DDC. Its DDC runs in an ADC DMA interrupt and is not an exclusive DREAM stage;
it may be included only when it preempts a timed stage. The STM32 default also
samples at 2.5 Msps rather than this CH32 benchmark's 5 Msps. Do not treat
the two displayed headroom percentages as an MCU-to-MCU speed comparison.

The same physical board and IQ prefix were also tested with separate clean
optimization builds. `-O3` on DREAM/platform/RF with the existing `-Os`
FFmpeg library took 16.510 times realtime for fixture decode, versus 19.272
at all-`-Os` (14.3% less CPU work). Its RF DDC took 44.922 times its
deadline, versus 45.298 at `-Os`; a compiler flag alone did not fix that
path. Conversely, `-O3` FFmpeg with `-Os` DREAM/platform took 18.952 times
realtime (1.7% less CPU work). Both mixed builds produced the identical
229,376-sample PCM hash `93b97aecdffea023` and clean allocator integrity.
Their V5F text+rodata sizes are 825,670 and 891,370 bytes, respectively,
versus 697,558 bytes at all-`-Os` before the descriptor cut below. A true
all-`-O3` link overflowed the 896 KiB V5F flash partition by 104,272 bytes
in that baseline; after the descriptor cut it still overflows by 65,784 bytes.
FFmpeg's `--enable-small`
silently appends `-Os` after user CFLAGS, so the fast codec build explicitly
uses `--disable-small`; its generated `config.mak` was checked before testing.
These figures are not an STM32H743-versus-CH32H417 comparison: the MCU
backend, IQ input mode, memory placement, and timing instrumentation must
be held equal for that claim.

`elf-size-analyze -F` exposed several generic FFmpeg tables in the fast build:
`av_pix_fmt_descriptors` (27,872 bytes), `codec_descriptors` (15,176 bytes),
and `avcodec_options` (17,328 bytes). The CH32-only AAC descriptor now replaces
the generic codec registry, reducing the all-`-Os` linked text/rodata from
697,558 to 677,824 bytes (19,734 bytes). The physical board replay still
produced `result=0`, the same 229,376 PCM samples and the exact same
`93b97aecdffea023` hash. The pixel-format and option tables remain; trimming
them requires more audio-only API specialization and the same decoder check.
By contrast,
`ff_cbrt_tab` (32,768 bytes) and the xHE LSF dictionary (16,384 bytes) are
codec data and should not be removed merely because they are large.

The decisive issue was flash instruction fetch: the same 16-million-`addi`
loop took about 988 million `cycle` counts uncached, versus 16 million from
ITCM. With I-cache enabled it takes 16,002,887 cycles from flash. WCH's
`EVT/EXAM/CPU/ICache` example enables cache in startup before `mret`, while
its reset continuation runs from RAM. Our linker had left that `.load`
continuation in flash. The port now copies `.load` to ITCM and applies the
SDK's PMP/cache sequence there. Earlier attempts to write cache/prefetch
CSRs from the running fixture stalled USB; they are not part of the image.

The FFmpeg fixture reserves a 296 KiB bounded heap and allocates about 847 KiB
on V5F, plus about 4 KiB of V3F launcher code/stack, within the chip's
896 KiB physical SRAM. The mono profile omits initialization and retention
of the unused 22 KiB Parametric Stereo VLC table; two 4 KiB writable lookup
tables live in otherwise-free ITCM. Its persistent 59 KiB SBR context occupies
the unused part of V3F's 64 KiB RAM_CODE bank, starting at `0x20101000`;
the build checks that the V3F image ends before that address. This is a
diagnostic proof-of-fit, not a live ADC/I2S validation. The FFmpeg live
receiver now also links within the physical 896 KiB SRAM, using approximately
875 KiB of V5F storage; see `../ch32h417/README.md`. The normal FDK receiver
retains its 600 KiB linker cap. The host's 268 KiB heap budget
does not predict RV32 fragmentation: 268 KiB and 284 KiB board heaps failed
`avcodec_open2()` on 8 KiB and then 4 KiB requests, respectively. The 296 KiB
image opened and decoded the eight-second prefix without allocator failures.
The native full-IQ profile puts 194,384 bytes into the 194,560-byte
acquisition overlay bank at peak, with another 25,760 bytes spilling into
the general heap; reducing that 190 KiB bank alone is unsafe.
The separate live FFmpeg image now links within SRAM, but has not passed a
real-time or RF/audio qualification; its measured fixture and DDC costs above
show that fitting memory alone is insufficient.
For a faster strict hardware regression, make a 10-second prefix with
`ffmpeg -i INPUT.wav -t 10 -c:a copy /tmp/ch32-iq-10s.wav` and run the
streamer with `--expect-hash c0048a374344ca1f --expect-samples 319488`.
The streamer also supports `--pcm-dump FILE --stop-after-dump` for the
3,670,016–3,932,160-sample diagnostic window and `--stop-after-au 338` for
the compressed-frame trace.

### September 30: upstream AU parity repaired with float FEC

The AU 338 discrepancy below predates the recent GLM/Zbb changes: it was
already recorded in commit `582ebd51`. The September 30 FFmpeg replay found
two compressed-input differences in 472 AUs: AU 338 byte 30 differed by one
bit (`3b`/`bb`), and AU 351 byte 77 differed by three bits (`4d`/`58`).
Injecting the AU 338 bit into the native test reproduced the MCU rejection;
this is not a PCM rounding error inside FFmpeg. The injection hook is native
test-only (`IQ_FFMPEG_AU_XOR=338:30:80`), never a receiver workaround.

Diagnostic `FEC_TRACE=1 FEC_FLOAT=0` fingerprints bracket the soft input,
quantized branch metrics, and traceback output. All 831 FEC calls aligned;
no matching branch fingerprint produced a different output fingerprint.
The MSC calls preceding AU 338 (603 and 605, 1,750 output bits each) differed
at the quantized-metric/decoded-bit boundary. Disabling FMA contraction did
not fix either packet. GCC versus Clang on the host removed the AU 351
difference, confirming sensitivity to numeric/toolchain details.

The old integer policy normalizes individual soft distances to mean 10,
truncates the combined branch metrics to integers, and clamps them at 1023.
Using the original float trellis avoids that precision loss while retaining
the CH32 packed traceback. The CH32 Makefile now defaults to `FEC_FLOAT=1`;
`FEC_FLOAT=0` remains an explicit comparison option. Use separate build
directories for different command-line configurations.

On the actual 400 MHz V5F, Zbb/O3 FFmpeg fixture:

| Measurement | Integer FEC | Float FEC |
|---|---:|---:|
| Host/MCU compressed-input hash differences | 2/472 | **0/472** |
| Accepted audio AUs, MCU / native | 434 / 435 | **449 / 449** |
| Fixture compute share (diagnostic replay) | about 0.642 | **0.584** |
| Static SRAM change | baseline | **+128 bytes** |

All per-AU result and sample-count records also match with float FEC.
Allocator failures and integrity flags are zero. These CPU numbers exclude
live ADC/DDC and I2S deadlines, and diagnostic USB overhead varies.
PCM is not bit-exact across platforms: a late 196,608-sample window differs
by at most 2 S16 counts, RMS error 0.266 counts (78.87 dB signal/error).
Before the FEC fix, that window differed by up to 2,400 counts, RMS 253.58.
Current full PCM hashes are `3193e0e171029d8b` (native) and
`57ec61217b23e187` (V5F), both 3,866,624 interleaved samples at 32 kHz.
Cross-platform correctness therefore requires packet/result parity plus
numeric PCM comparison, not equal FNV hashes.

Trace comparison:

```sh
python3 mcu-pilot/ch32h417-usb-fixture/tools/compare_decoder_trace.py HOST.log MCU.log
```

Separately, the MCU integer formatter had a nine-byte reverse-digit buffer
but uint32 decimal output requires ten digits. This could overwrite its
stack for billion-scale counters and large negative AVERROR values. The
buffer is fixed; `make -C mcu-pilot/ch32h417 stdio-formatter-test` passes
ASan/UBSan, and hardware emits `FORMAT_PROBE pass=1`.

The following is the earlier FDK qualification record (not the latest
FFmpeg/float-FEC result):

On the Pune recording, the first 319,488 PCM samples match bit-for-bit on
V5F and the native host. The full-file host hash is `fbd28a1bcd5924db`;
the board produced `1e0c17fcdde74eb7`. Both produced 5,443,584 samples,
443 correct audio AUs, and passed allocator integrity checks. Sparse hashes
match through sample 3,670,016. The first differing PCM sample is 3,908,078:
AU 338 has a single compressed-bit difference at byte 30 (`0x3b` host,
`0xbb` board). AU 339 has identical compressed bytes but different PCM from
the altered decoder state. Thus the full-file exact hash is **not yet a
passing regression**; the upstream DRM soft-decision/bit-assembly path needs
investigation. Do not patch the fixture bytes or relax its hash comparison.

This combined image reserves the V3F launcher's RAM code/vector and
stack; its V5F side puts FDK bulk storage in DTCM and keeps a 272 KiB Dream
heap contiguous in shared SRAM. This diagnostic image temporarily permits up
to 640 KiB of V5F SRAM; the normal receiver retains its 600 KiB linker cap.
