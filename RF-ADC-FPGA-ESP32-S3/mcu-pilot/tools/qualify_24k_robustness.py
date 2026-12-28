#!/usr/bin/env python3
"""Compare Dream's finite 24/48 ksample/s decode under RF impairments."""

from __future__ import annotations

import argparse
import collections
import dataclasses
import hashlib
import pathlib
import re
import subprocess
import tempfile

import numpy as np

from prepare_spyserver_fixture import DRM_OFFSET_HZ, INPUT_RATE


@dataclasses.dataclass(frozen=True)
class Case:
    name: str
    residual_hz: float = 0.0
    added_snr_db: float | None = None
    fading: str = "none"


CASES = (
    Case("clean"),
    Case("cfo_m100", residual_hz=-100.0),
    Case("cfo_m50", residual_hz=-50.0),
    Case("cfo_p50", residual_hz=50.0),
    Case("cfo_p100", residual_hz=100.0),
    Case("cfo_m1000", residual_hz=-1000.0),
    Case("cfo_m500", residual_hz=-500.0),
    Case("cfo_p500", residual_hz=500.0),
    Case("cfo_p1000", residual_hz=1000.0),
    Case("awgn_24db", added_snr_db=24.0),
    Case("awgn_18db", added_snr_db=18.0),
    Case("awgn_15db", added_snr_db=15.0),
    Case("flat_fade", fading="flat"),
    Case("multipath_mild", fading="multipath_mild"),
    Case("multipath", fading="multipath"),
    Case("multipath_mild_m100", residual_hz=-100.0, fading="multipath_mild"),
    Case("multipath_mild_p100", residual_hz=100.0, fading="multipath_mild"),
    Case("multipath_m100", residual_hz=-100.0, fading="multipath"),
    Case("multipath_p100", residual_hz=100.0, fading="multipath"),
    Case("flat_fade_awgn24", added_snr_db=24.0, fading="flat"),
    Case("multipath_awgn24", added_snr_db=24.0, fading="multipath"),
)

REPORT_RE = re.compile(
    r"qualification rc=(?P<rc>-?\d+) rate=(?P<rate>\d+) "
    r"input=(?P<input>\d+) calls=(?P<calls>\d+) pcm=(?P<pcm>\d+) "
    r"nonzero=(?P<nonzero>\d+) peak=(?P<peak>\d+) "
    r"pcm_rate=(?P<pcm_rate>\d+) channels=(?P<channels>\d+) "
    r"hash=(?P<hash>[0-9a-f]+) sink_errors=(?P<sink_errors>\d+)"
)
PCM_BLOCK_SAMPLES = 38_400  # 400 ms, 48 kHz, signed-16-bit stereo


def mix_and_impair(raw: np.ndarray, case: Case, seed: int) -> np.ndarray:
    iq = raw.reshape(-1, 2).astype(np.float32)
    samples = np.arange(iq.shape[0], dtype=np.float32)
    angle = (2.0 * np.pi * DRM_OFFSET_HZ / INPUT_RATE) * samples
    cosine = np.cos(angle)
    sine = np.sin(angle)
    mixed = np.empty_like(iq)
    mixed[:, 0] = iq[:, 0] * cosine + iq[:, 1] * sine
    mixed[:, 1] = iq[:, 1] * cosine - iq[:, 0] * sine

    if case.residual_hz != 0.0:
        # Apply residual CFO after the established float32 4,999.82 Hz mixer.
        # A float64, modulo-reduced phase prevents long-record oscillator
        # quantization from masquerading as phase noise in the CFO test.
        precise_samples = np.arange(iq.shape[0], dtype=np.float64)
        residual_phase = np.remainder(
            (2.0 * np.pi * case.residual_hz / INPUT_RATE) * precise_samples,
            2.0 * np.pi,
        )
        residual_cos = np.cos(residual_phase).astype(np.float32)
        residual_sin = np.sin(residual_phase).astype(np.float32)
        shifted = np.empty_like(mixed)
        shifted[:, 0] = mixed[:, 0] * residual_cos - mixed[:, 1] * residual_sin
        shifted[:, 1] = mixed[:, 0] * residual_sin + mixed[:, 1] * residual_cos
        mixed = shifted

    if case.fading == "flat":
        # Deterministic slow selective-strength cycle: one fade to -20 dB in
        # amplitude every 2.5 seconds, without inventing a discontinuity.
        time_s = samples / np.float32(INPUT_RATE)
        gain = 0.55 + 0.45 * np.cos(2.0 * np.pi * 0.4 * time_s)
        mixed *= gain[:, None]
    elif case.fading in ("multipath_mild", "multipath"):
        # Both echoes remain inside Mode A's guard interval. The mild profile
        # is a -12 dB, 0.5 ms path at 0.2 Hz differential Doppler; the stress
        # profile is -6.9 dB, 1 ms, and 0.7 Hz.
        mild = case.fading == "multipath_mild"
        delay = INPUT_RATE // (2000 if mild else 1000)
        delayed = np.zeros_like(mixed)
        doppler_hz = 0.2 if mild else 0.7
        phase = 2.0 * np.pi * doppler_hz * samples[:-delay] / INPUT_RATE
        echo_i = mixed[:-delay, 0] * np.cos(phase) - mixed[:-delay, 1] * np.sin(phase)
        echo_q = mixed[:-delay, 0] * np.sin(phase) + mixed[:-delay, 1] * np.cos(phase)
        delayed[delay:, 0] = echo_i
        delayed[delay:, 1] = echo_q
        mixed += np.float32(0.25 if mild else 0.45) * delayed
    elif case.fading != "none":
        raise ValueError(f"unknown fading profile: {case.fading}")

    if case.added_snr_db is not None:
        # SNR is relative to the recorded composite's pre-impairment RMS. The
        # recording already contains its real on-air noise; this number names
        # only the additional deterministic AWGN layer.
        reference = raw.reshape(-1, 2).astype(np.float32)
        signal_power = float(np.mean(np.square(reference, dtype=np.float64)))
        noise_power = signal_power / (10.0 ** (case.added_snr_db / 10.0))
        rng = np.random.default_rng(seed)
        mixed += rng.normal(0.0, np.sqrt(noise_power), mixed.shape).astype(np.float32)

    np.clip(np.rint(mixed), -32768, 32767, out=mixed)
    return mixed.astype("<i2")


def resample_cs8(source: np.ndarray, rate: int, output: pathlib.Path) -> None:
    with tempfile.TemporaryDirectory(prefix="dream-rate-resample-") as temp_name:
        temp = pathlib.Path(temp_name)
        source_path = temp / "impaired.iq192"
        result_path = temp / f"impaired.iq{rate // 1000}"
        source.tofile(source_path)
        subprocess.run(
            [
                "ffmpeg", "-v", "error", "-y", "-f", "s16le",
                "-ar", str(INPUT_RATE), "-ac", "2", "-i", str(source_path),
                "-ar", str(rate), "-f", "s16le", str(result_path),
            ],
            check=True,
        )
        result = np.fromfile(result_path, dtype="<i2").astype(np.float32)
    scale = 120.0 / float(np.max(np.abs(result)))
    np.clip(np.rint(result * scale), -127, 127).astype(np.int8).tofile(output)


def run_decoder(
    runner: pathlib.Path, fixture: pathlib.Path, rate: int, pcm: pathlib.Path
) -> dict[str, str]:
    process = subprocess.run(
        [str(runner), str(fixture), str(rate), str(pcm)],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    match = REPORT_RE.search(process.stdout)
    if match is None:
        raise RuntimeError(f"no qualification report for {fixture}:\n{process.stdout}")
    report = match.groupdict()
    report["process_rc"] = str(process.returncode)
    return report


def pcm_block_hashes(path: pathlib.Path) -> list[str]:
    samples = np.fromfile(path, dtype="<i2")
    hashes = []
    for start in range(0, samples.size - PCM_BLOCK_SAMPLES + 1, PCM_BLOCK_SAMPLES):
        block = samples[start : start + PCM_BLOCK_SAMPLES]
        hashes.append(hashlib.sha256(block.tobytes()).hexdigest())
    return hashes


def matching_blocks(reference: list[str], candidate: list[str]) -> int:
    overlap = collections.Counter(reference) & collections.Counter(candidate)
    return sum(overlap.values())


def main() -> None:
    pilot_dir = pathlib.Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input", type=pathlib.Path,
        default=pilot_dir / "assets" / "spyserver-778k.iq192",
    )
    parser.add_argument(
        "--runner", type=pathlib.Path,
        default=pilot_dir / "build" / "qualification-runner" / "dream",
    )
    parser.add_argument("--seconds", type=int, default=30)
    parser.add_argument("--seed", type=int, default=0xD34A)
    parser.add_argument("--case", action="append", dest="selected_cases")
    parser.add_argument("--work-dir", type=pathlib.Path)
    args = parser.parse_args()

    if not args.runner.is_file():
        raise SystemExit(
            "qualification runner is missing; run "
            "DREAM_QUALIFICATION_RUNNER=1 ./mcu-pilot/tools/build_portable_host.sh"
        )
    if args.seconds <= 0:
        raise SystemExit("--seconds must be positive")
    wanted = set(args.selected_cases or ())
    cases = tuple(
        case for case in CASES
        if not wanted or case.name == "clean" or case.name in wanted
    )
    missing = wanted - {case.name for case in CASES}
    if missing:
        raise SystemExit(f"unknown case(s): {', '.join(sorted(missing))}")

    count = args.seconds * INPUT_RATE * 2
    raw = np.fromfile(args.input, dtype="<i2", count=count)
    if raw.size != count:
        raise SystemExit(f"short IQ recording: got {raw.size // 2} complex samples")

    temporary = None
    if args.work_dir is None:
        temporary = tempfile.TemporaryDirectory(prefix="dream-24k-qualification-")
        work_dir = pathlib.Path(temporary.name)
    else:
        work_dir = args.work_dir
        work_dir.mkdir(parents=True, exist_ok=True)

    print("case                  24k rc/pcm/hash/valid           48k rc/pcm/hash/valid           verdict")
    print("--------------------  ------------------------------  ------------------------------  -------------")
    failures = 0
    clean_blocks: list[str] | None = None
    for case in cases:
        case_digest = hashlib.sha256(case.name.encode("ascii")).digest()
        case_seed = args.seed ^ int.from_bytes(case_digest[:4], "little")
        impaired = mix_and_impair(raw, case, case_seed)
        reports: dict[int, dict[str, str]] = {}
        block_lists: dict[int, list[str]] = {}
        for rate in (24000, 48000):
            fixture = work_dir / f"{case.name}-{rate // 1000}k.cs8"
            pcm = work_dir / f"{case.name}-{rate // 1000}k.pcm"
            resample_cs8(impaired, rate, fixture)
            reports[rate] = run_decoder(args.runner, fixture, rate, pcm)
            block_lists[rate] = pcm_block_hashes(pcm)
        if case.name == "clean":
            common = (
                collections.Counter(block_lists[24000])
                & collections.Counter(block_lists[48000])
            )
            clean_blocks = list(common.elements())
            if not clean_blocks:
                raise RuntimeError("clean 24/48 PCM has no common audio blocks")
        if clean_blocks is None:
            raise RuntimeError("the clean case must be first")
        valid = {
            rate: matching_blocks(clean_blocks, block_lists[rate])
            for rate in (24000, 48000)
        }
        if case.name == "clean":
            verdict = (
                "PASS"
                if valid[24000] == len(clean_blocks)
                and valid[48000] == len(clean_blocks)
                else "REGRESSION"
            )
        elif valid[24000] >= valid[48000] and valid[24000] != 0:
            verdict = "NO-REGRESSION"
        elif valid[24000] < valid[48000]:
            verdict = "REGRESSION"
        else:
            verdict = "BOTH-FAIL"
        if verdict in ("REGRESSION", "BOTH-FAIL"):
            failures += 1
        columns = []
        for rate in (24000, 48000):
            report = reports[rate]
            columns.append(
                f"{report['rc']:>2}/{report['pcm']:>6}/{report['hash'][:8]}/{valid[rate]:02}"
            )
        print(f"{case.name:20}  {columns[0]:30}  {columns[1]:30}  {verdict}")

    if temporary is not None:
        temporary.cleanup()
    print(f"summary cases={len(cases)} passed={len(cases) - failures} failed={failures}")
    raise SystemExit(0 if failures == 0 else 1)


if __name__ == "__main__":
    main()
