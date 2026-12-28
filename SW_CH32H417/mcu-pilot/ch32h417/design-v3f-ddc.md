# V3F DDC split: feasibility, bandwidth, and bring-up plan

Shifting the RF DDC front end off the V5F onto the dormant V3F core. This
document records the measured constraints, the verdict, and the increment
that is already merged (the bit-exact split API), plus the bring-up checklist.

## Verdict

### 2026-10-27 instruction profile and optimization candidates

The GLM firmware was observed with `AFCSM`, advancing correct-AU counters,
zero RF faults/restarts, and a lifetime V3F ISR maximum of 41,452 cycles
(414.52 us at 100 MHz). Capture: `/tmp/ch32-v3f-performance-baseline-live.log`.
The DMA period remains 400 us. The relaxed 625 us fault threshold is a burst
cutoff; it does not increase sustainable processing time per block. These
observations provide a baseline, not mean/percentile ISR measurements.

`tools/profile_v3f_elf.py` executes the actual RV32 ELF with Unicorn and
counts frontend instructions and data accesses. A `-g` rebuild's executable
section was byte-identical to the existing V3F ELF. Forty deterministic
800-sample PRNG blocks, including startup and bank history, gave:

| Frontend work | Executed instructions/block | Share |
| --- | ---: | ---: |
| 39-tap complex rational-resampler FIR | 9,333 | 40.1% |
| 17-tap RF anti-alias prefilter, including bank-boundary helper | 7,645 | 32.8% |
| NCO lookup and quadrant handling | 1,601 | 6.9% |
| Remaining mixer, state, clipping, output and call overhead | 4,722 | 20.3% |
| **Total** | **23,301** | **100%** |

These are instruction counts, **not cycle estimates**. The emulator does not
model the V3F pipeline, instruction fetch or dual-core SRAM contention. Per
bank it observed 1,692 ADC halfword reads, 900 prefilter coefficient reads,
about 742 resampler coefficient reads, and 263 stack reads. The resampler's
packed-I/Q word load requires three sign-extraction shifts per tap. The
unrolled prefilter reloads nine coefficients per 250 ksps input and places
substantial pressure on registers. They are the primary optimization targets;
removing the required RF filter is not a candidate.

| Candidate | Instructions/block | Reduction from baseline |
| --- | ---: | ---: |
| Leave unused CIC integrator fields untouched in the bypass profile | 23,077 | 1.0% |
| Above + signed halfword FIR loads | 21,574 | 7.4% |
| Above + two-tap unrolling of the first contiguous FIR run | 20,860 | 10.5% |

All four binaries produced identical output SHA-256
`d0f4371d2eb48d0e4077b22678570b3f345825f8856385f2f2d6c26850a81d4b`
and complete final DDC-state SHA-256
`fc840697177b02f79592cd943d9c78d52afd40eb0d850b1dfff745557473c6ad`.
The combined candidate also passed the host filtered split-equivalence and
RF rejection tests. It retains all coefficients, rounding, tap order,
saturation and history. Halfword loads add one data-memory access per FIR
tap, so the instruction reduction needs board timing confirmation before
being described as a speedup. Both FIR changes are opt-in; they have not been
flashed or enabled in the working receiver. The combined candidate's native
code ends at `0x201034ec`, leaving only 20 bytes in its current code region.

Reproduce with the installed toolchain prefix substituted for `/path/to/`:

```sh
make -j4 -C mcu-pilot/ch32h417-usb-fixture v3-ddc-elf \
  CROSS_COMPILE=/path/to/riscv32-esp-elf- \
  BUILD_DIR=/tmp/ch32-v3f-analysis V3_DDC_EXTRA_CFLAGS=-g
python3 mcu-pilot/ch32h417/tools/profile_v3f_elf.py \
  --elf /tmp/ch32-v3f-analysis/v3-ddc.elf \
  --addr2line /path/to/riscv32-esp-elf-addr2line \
  --output /tmp/ch32-v3f-profile.json
```

For the combined candidate, use a separate build directory and set
`V3_DDC_EXTRA_CFLAGS='-g -DDREAM_CH32_RF_FIR_HALFWORD_LOADS=1 -DDREAM_CH32_RF_FIR_UNROLL2=1'`.
Priorities after this candidate are reducing prefilter coefficient/register
traffic, then measuring memory placement under simultaneous V5F decode load.
NCO lookup accounts for only 7% of instructions; growing its table in the
already-full 4 KiB data region has a lower expected return. Sparse ADC health
sampling and rare ring-wrap copies are secondary targets.

The historical bring-up records below precede the current locking firmware.

The filtered split image now applies the same 17-tap RF filter as the
monolithic 2 Msps image before V3F's 8:1 selection. The V3F control block
echoes the filter and gain settings; V5F refuses a mismatched image. STOP
acknowledgement resets V3F DMA parity, DDC history and ring counters before
V5F can restart acquisition. The filtered frontend/channel composition passes
the sample-exact host test and both ELFs pass their memory/link audits. The
first filtered board run measured a 28,584-cycle maximum against the V3F's
40,000-cycle bank deadline and no faults or dropped pairs through 102,941
banks. It has not acquired a DRM signal on the same antenna that yielded
occasional matches in the monolithic image. The next diagnostic image reports
sparse raw ADC and filtered I/Q ranges plus measured ADC cadence in split mode.
The prefiltered split should remain experimental until an on-air lock/audio
run passes.

The diagnostic board run reached 205,341 ADC banks without a pipeline fault;
its maximum V3F ISR was 30,465 cycles. `ar=2000000` confirms the sample
cadence. `av` reported codes around 0–840 with a mean near 380, while a DC
meter measured 1.60 V at PA3. That probe sampled every eighth ADC value,
which observes just one phase of any signal at a multiple of 250 kHz and can
give a misleading mean. The probe now steps by seven samples to cover every
decimator phase. The earlier standalone raw capture reported 1669–2434 with
no rail hits. The diagnostic run also accumulated CIC/output clipping and no
frequency-acquisition matches. The full-phase probe subsequently read
1618–2473 codes with mean around 2050 and zero rail hits, matching the
1.60 V meter reading. The ADC path is healthy; the low `av` was a sampling
artifact. With 248,009 banks, the gain-3/post-gain-2 run had 194,075 CIC
and 359,491 output clips. The gain-1/post-gain-1 run reached 120,009 banks
with zero clips or faults, but still had no frequency-acquisition matches.
The earlier raw spectrum has a roughly -31 dBFS 521 kHz signal and around
-83 dBFS near the 778 kHz wanted band. The old 13-tap filter attenuated
521 kHz by only about 45 dB, leaving it above the wanted spectrum. A new
17-tap FIR targets the 500-550 kHz image band; its host full-chain tests
measure 56-57 dB rejection at 521/531/537 kHz, 41.3 dB broadband adjacent
rejection, 0.90 dB wide-channel edge loss and zero synthetic-input clips.
The new firmware passes ELF memory audits. Its board run reached 16,043,208
V3F ADC banks with zero pipeline faults, zero DDC clips, and a 32,966-cycle
maximum against the 40,000-cycle deadline. It still had no frequency matches
or DRM lock. A contemporaneous twelve-frame raw ADC capture measured codes
1590–2461 with no rail hits. The 778–787 kHz band averaged -86.9 dBFS per
FFT bin, level with adjacent bands; strong signals near 335–357 kHz reached
about -29 dBFS. The wanted channel is not visible at PA3 in this capture.
The WCH ADC's x4 PGA is being checked in a separate spectrum image before
considering it in the live split.

Experimental **split**: V3F owns ADC1/TIM3/DMA1_CH1 and runs the NCO mixer +
rational resampler; the V5F keeps the 48 ksps channel FIR and everything
downstream. Its real ISR deadline must pass before declaring it feasible;
moving the entire DDC has still less estimated margin at the stock clock.

**Hardware result:** the initial flash-table implementation measured an
early **62,085 cycles (621 µs)** and correctly failed the 40,000-cycle
(400 µs) deadline. Copying its hot tables into the already reserved 4 KiB
V3F data region reduced the observed maximum to **20,039 cycles (200 µs)**,
about **3.1× faster**, leaving roughly 50% of that core's block budget.
Foreground-only ring draining then failed during a demodulation burst;
making the V5F TIM2 ISR the sole drainer feeds its larger 4096-pair IQ
queue even while foreground demodulation runs. The revised live image
maintained advancing ADC/DDC/IQ counters and zero latched faults in the
no-antenna test. This is not a full radio/audio-load or soak qualification.
Split mode remains experimental and disabled by default; single-core live
is the fallback.

The original cycle CSR returned zero. The measurements above use the SDK
CoreMark SysTick0 timebase, independently checked at approximately 100 MHz.
The deadline guard remains enabled and propagates failures to V5F.

## Measured hardware facts (from SDK/EVT sources)

- `NVIC_SetAllocateIRQ(IRQn, Core_ID_V3F)` (`core_riscv.h`) routes any
  peripheral IRQ with `IRQn > 31` to the V3F. The ADC DMA interrupt can fire
  natively on the V3F.
- `EVT/EXAM/CPU/HSEM/HSEM_CoreNotification` proves V5F→V3F wake-up via
  `HSEM_ID0` (`HSEM_ITConfig` + `PWR_EnterSTOPMode(WFE)` on V3F). Semaphores
  live in the peripheral domain, so they are coherent for both cores.
- The SDK V3F linker script (`EVT/EXAM/SRC/Ld/V3F/Link_v3f.ld`) maps
  `0x20110000 + 448K` as V3F `RAM`, marked `xrw` — the same SHARED bank the
  V5F uses. Cross-core SRAM visibility is a first-class SDK pattern.
- V3F core clock is **100 MHz** in the stock
  `SYSCLK_400M_CoreCLK_V5F_400M_V3F_100M_HSE` configuration (120 MHz only in
  the 480 MHz/V5F@240 configuration, which would slow the decoder — rejected).
- The V5F data path has **no data cache over SRAM** (the icache caches XIP
  flash lines only), so producer/consumer flags in SHARED are coherent.
- The DDC is deliberately fixed-point integer and needs no FPU.

## Bandwidth (the question that started this)

One 800-sample ADC block (400 µs) produces 19-20 front-end I/Q pairs of
2×16 bits: **76–80 bytes per 400 µs = 192 KB/s** V3F→V5F, plus 8 bytes of
producer/consumer counter traffic. V5F→V3F carries retune commands only
(bytes/s). The SRAM bus moves this in well under 1% of one block period.
Bandwidth is a **non-constraint**; the design question is compute and
placement.

## Compute budget (why split, not full move)

| Stage (per 800-sample block) | V5F cycles (measured) |
| --- | --- |
| NCO mixer + bookkeeping | 4,164 |
| 39-tap rational resampler | 7,052 |
| 79-tap channel FIR | 8,367 |
| **Total monolithic DDC** | **19,583** |

V3F budget at 100 MHz: 40,000 cycles/block. A 1.5–3× V5F cycle count is
only a planning assumption, not a measured V3F result:

- Front end (mixer + resampler, ~11,216 V5F cycles) → expected 17-34k V3F
  cycles = **42-84% of budget: feasible, must be measured on board.**
- Full DDC (19,583 V5F cycles) → expected 29-59k V3F cycles = 73-147% of
  budget: **no production margin, rejected.**
- V5F keeps the 8,367-cycle channel FIR: DDC cost drops from 0.122 to
  roughly 0.05 V5F core, and 2,500 ADC interrupts/s leave the V5F entirely.

## Placement (corrected October 1, 2026)

The earlier 32 KiB SHARED carve reduced the 296 KiB DREAM heap to 264 KiB
and prevented construction. A late steady-state heap measurement does not
represent the startup requirement. The split now preserves **296 KiB**;
the single-core default layout is unchanged.

| Address / size | Owner |
| --- | --- |
| `20100000` / 13.25 KiB | V3F executable code, native RAM_CODE |
| `20103500` / 4.25 KiB | V3F data/BSS |
| `20104600` / 8 KiB | Cross-core IQ ring, 2048 pairs / 42.7 ms |
| `20106600` / 256 B | Mailboxes and telemetry |
| `20107600` / 2 KiB | V3F stack |
| `20107e00` / 33280 B | V5F AAC context |
| `20110000` / 256 B | V3F reset loader |
| `20110100` / 3200 B | V3F ADC double buffer, DMA-accessible SHARED |
| V5F DTCM / 60320 B | Persistent FFmpeg SBR context |
| V5F DTCM / 168336 B | Acquisition/SBR bulk phase overlay |

The bulk overlay shrinks from 190 KiB to the SBR working-state requirement,
freeing 26224 bytes. This alone cannot accommodate the 60320-byte SBR
context: moving the 33280-byte AAC context into upper RAM_CODE and the
1216-byte RF tables into SHARED makes the combined layout fit. We do **not**
give the whole 64 KiB bank to V3F; both linkers assert disjoint ownership.
V3F hot NCO/channel/resampler copies use its 4.25 KiB data region. The filtered
image ends BSS at `0x20104440`, leaving 448 bytes before the ring; do not add
BSS without re-budgeting.
ADC DMA cannot target RAM_CODE, so its buffer remains in the already
reserved SHARED prefix, not in CPU-local data.

Ring counters use acquire/release loads/stores (no atomic RMW or V3F A
extension needed). V5F publishes `consumed_pairs` after copying/filtering.
START is deferred until IQ consumption begins; V3F publishes initialization
before waking V5F. V5F's TIM2 ISR services the ring independently of
foreground IQ fetch; per-block HSEM
notifications are not implemented. ADC, ring-full and deadline failures
are published and latched by V5F, not silently swallowed.

All V3F DDC objects use `-O3`. The combined image must include flash
`.rodata` and `.data` initializers, not only executable sections. Explicit
non-empty LOAD-section selection avoids enormous padding from RAM `.fini`
sections; the packager rejects images exceeding 960 KiB. Sub-makes pin the
V3F build directory so a custom V5F BUILD_DIR cannot package a stale image.

The bare-metal V3F main uses `-ffreestanding`: without it, GCC at `-O3`
converted its local memset loop into an infinite self-call. An ELF audit
rejects that regression. SDK `SystemInit()` must be followed by
`SystemAndCoreClockUpdate()` before using HCLKClock (otherwise it is zero).
TIM2's V5F wake divider is 999/39 at 100 MHz, actually 400 µs rather than
the earlier accidental 4 ms. Telemetry must copy `io.latched` before filling
live V3F fields; copying afterward erased all bring-up breadcrumbs.

## What is already merged

- `dream_ch32_rf_ddc_process_frontend()` (mixer + resampler only) and
  `dream_ch32_rf_ddc_channel_filter()` (standalone channel FIR): the exact
  split boundary, same source file, template-instantiated so the monolithic
  path is codegen-identical (all pinned rf-ddc hashes unchanged).
- `make rf-ddc-split-test`: proves frontend+channel composition is
  bit-identical to the monolithic DDC over blocker+noise excitation,
  including clip-counter partitioning and a check that the split point is
  actually inside the signal path.

## October 1 verification

- Native composition test: 4793 pairs, identical monolithic/split hash
  `980f06779374d213`, zero clips.
- Full board IQ replay with the current FFmpeg archive, both the unchanged
  single-core memory layout and the revised split memory layout: 472 AUs,
  449 accepted, 3,866,624 stereo PCM samples at 32 kHz, identical checkpoints
  and final hash `a934329a5c060e6b`. Both report zero allocation failures and
  heap-integrity errors. This qualifies the smaller overlay and placement;
  the fixture does **not** exercise the V3F ADC/DDC path.
- This current-build A/B hash differs from the older recorded
  `57ec61217b23e187` baseline in **both** layouts, so it is not caused by the
  memory rearrangement. It is not a new independently verified host oracle.
- Native USB startup, receiver construction and ring consumption work with
  the repaired V3F image. No antenna was connected, so on-air lock/audio and
  worst-case ring runway under full decoder load remain unqualified.
- Combined experimental live image: 946696 bytes, below the 960 KiB flash
  capacity; linker bounds and the allocation/FPU ELF audits pass. Summing
  both ELFs' SRAM-addressed sections gives 901988 bytes / 880.85 KiB / 98.3%
  of 896 KiB. This exceeds the earlier 95% goal; stack and arena reservations
  are included, but linker slack is not useful contiguous heap space.
- Fast-table native composition test retains `980f06779374d213`, matching
  the flash-table split without changing any filter taps.
- The October 1 preselected image did not populate V3F ADC min/max/bias or
  V5F internal IQ-range telemetry; its zero fields were not ADC measurements.
  The filtered diagnostic image now samples these fields sparsely.

The final no-antenna run reached 162678 completed V3F blocks with zero
V3F/V5F fault flags, zero dropped pairs, zero heap failures/integrity errors,
and continuing watchdog feeds. Full audio CPU headroom and power remain
unmeasured. The experimental image was left flashed on the board; local
artifacts are in `build-ffmpeg-v3-ddc/`.

Build from source (do not reuse the same output directory for unrelated
backend/architecture configurations):

```sh
make -C mcu-pilot/ch32h417 AAC_BACKEND=ffmpeg V3F_DDC=1 \
  BUILD_DIR=build-ffmpeg-v3-ddc live-image
```

## Bring-up checklist (requires board)

1. V3F initializes the mailbox before launching V5F via `NVIC_WakeUp_V5F`;
   V5F native USB reports both cores' bring-up breadcrumbs.
2. V3F owns ADC/TIM3/DMA: counter-ramp DMA to SHARED; V5F validates the ramp
   and `NVIC_GetAllocateIRQ` shows the DMA IRQ on V3F.
3. Run `dream_ch32_rf_ddc_process_frontend` in the V3F DMA ISR; measure
   SysTick0 deltas against the 40,000-cycle budget (V3F's cycle CSR reads
   zero on this board; the SDK CoreMark port also uses SysTick0). If >70%, tune the
   V3F inner loops (unpack-once MAC loops; the V5F packed-table tricks do
   not port) before proceeding.
4. A/B the USB IQ fixture: V5F monolithic DDC vs V3F frontend + V5F channel
   filter must produce the same I/Q hash.
5. Only then flip the live image to the split path behind
   `V3F_DDC=1`-style build flags, keeping the monolithic build as fallback.
6. Watchdog: one IWDG is shared; V5F may only feed when V3F heartbeats via
   the ring producer counter, else a dead V3F must reset the board.

## Rejected alternatives

- Full DDC on V3F at 100 MHz: no cycle margin (above).
- 480 MHz clock config for a 120 MHz V3F: halves V5F decode speed.
- Shrinking the DREAM heap to fund a SHARED carve: startup fails before
  the IQ source is reached. Keep the heap and rearrange codec storage.
