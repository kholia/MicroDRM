# 24 versus 48 ksample/s robustness qualification

## Outcome

The 24 ksample/s path remains experimental. It is exact on the clean capture,
survives added noise and slow flat fading at least as well as 48 ksample/s, but
does not yet preserve 48 ksample/s robustness under moving multipath and some
carrier-offset acquisition conditions. The live firmware therefore continues
to default to 48 ksample/s.

This is deliberately stricter than checking for nonzero PCM. A wrong xHE-AAC
access unit can still make noise. The gate divides decoded 48 kHz stereo PCM
into 400 ms blocks and hashes every block. An impaired run receives credit only
for blocks that exactly match audio decoded by both clean 24 and clean 48
ksample/s references.

## Reproduce

The finite host runner uses the embedded source, checksum sink, input-exhaustion
and 512-call drain logic from the P4 firmware. It does not use Dream's ordinary
desktop file reader, because that reader intentionally paces and loops a file
forever.

From the repository root:

```sh
make build-qualification-runner
python3 ./mcu-pilot/tools/qualify_24k_robustness.py
```

Or run the build and gate together:

```sh
make qualify-24k
```

The gate currently exits nonzero because it has found real regression cases.
Generated CS8 and PCM files normally live in a temporary directory. Preserve
them for inspection with:

```sh
python3 ./mcu-pilot/tools/qualify_24k_robustness.py \
  --work-dir /private/tmp/dream-24k-robustness
```

Use repeated `--case` options for a subset. The clean reference is always run:

```sh
python3 ./mcu-pilot/tools/qualify_24k_robustness.py \
  --case awgn_18db --case flat_fade --case multipath_mild
```

The impairment is applied once to the saved 192 ksample/s RF recording before
separate 24 and 48 ksample/s resampling. Noise uses a stable per-case seed.
Residual CFO uses a float64 modulo-reduced oscillator, avoiding the accumulated
phase quantization of a long float32 oscillator. The fading profiles are:

- `flat_fade`: smooth 0.4 Hz gain cycle reaching -20 dB amplitude.
- `multipath_mild`: -12 dB echo, 0.5 ms delay, 0.2 Hz differential Doppler.
- `multipath`: -6.9 dB echo, 1 ms delay, 0.7 Hz differential Doppler.

Both echoes remain within the Mode-A guard interval. The recording already
contains its real on-air noise; `awgn_18db`, for example, means an additional
18 dB AWGN layer relative to the recorded composite RMS.

## August 2026 result

The default 30-second run found 59 PCM blocks common to both clean references.
Important rows were:

| Case | Exact clean blocks at 24k | Exact clean blocks at 48k | Result |
|---|---:|---:|---|
| clean | 59 | 59 | pass |
| added AWGN, 24 dB | 59 | 59 | no regression |
| added AWGN, 18 dB | 59 | 0 | 24k better in this acquisition |
| slow flat fade to -20 dB | 58 | 0 | 24k better in this acquisition |
| mild moving multipath | 0 | 59 | **24k regression** |
| stress moving multipath | 0 | 59 | **24k regression** |
| mild multipath with -100 Hz bias | 59 | 59 | no regression |
| stress multipath with +100 Hz bias | 59 | 59 | no regression |

The bias experiments show that the failure is acquisition-basin sensitive, not
a simple lack of decoder throughput. No single tested bias fixed every fading
case, so a hardcoded offset is not an acceptable repair. Small CFO cases also
showed non-monotonic failures in both paths, confirming that “PCM was produced”
is too weak an acceptance condition.

## Next safe work

Do not make 24 ksample/s the default yet. The safest next candidates are:

1. Detect bad acquisition using FAC/SDC/audio integrity and retry acquisition
   with controlled frequency hypotheses rather than a permanent mixer bias.
2. Test an intermediate real-IF rate with more spectral guard, supplied by a
   rational C6 resampler, if its end-to-end saving remains worthwhile.
3. Longer term, retain complex zero IF through synchronization and OFDM; that
   is the architecture required for a genuinely safe 12 ksample/s channel.

Every repair must retain the clean exact-PCM gate and then make this fading
matrix green before the live default changes.
