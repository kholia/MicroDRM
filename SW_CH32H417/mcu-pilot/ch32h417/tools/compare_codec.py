#!/usr/bin/env python3
"""Alternate scalar codec benchmarks and compare full float PCM waveforms."""
import argparse
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--pairs", type=int, default=5)
    parser.add_argument("--repeats", type=int, default=21)
    args = parser.parse_args()
    if args.pairs < 1 or args.repeats < 1:
        parser.error("pairs/repeats must be positive")
    root = Path(__file__).resolve().parents[3]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    builds = {"baseline": args.baseline_build.resolve(), "candidate": args.candidate_build.resolve()}
    waveforms = {}
    for name, build in builds.items():
        waveform = args.output.with_name(args.output.stem + f"-{name}.f32")
        waveforms[name] = waveform
        subprocess.run([sys.executable, str(Path(__file__).with_name("benchmark_codec.py")),
                        "--ffmpeg-build", str(build), "--repeats", "1", "--output",
                        str(args.output.with_name(args.output.stem + f"-{name}-warmup.json"))],
                       env=dict(os.environ, CODEC_PCM_DUMP=str(waveform)), check=True,
                       stdout=subprocess.DEVNULL)
    runs = {name: [] for name in builds}
    for pair in range(args.pairs):
        for name in (("baseline", "candidate") if pair % 2 else ("candidate", "baseline")):
            text = subprocess.check_output([str(builds[name] / "ch32-codec-benchmark"),
                str(root / "mcu-pilot/assets/pune_xhe_32k.raw"),
                str(root / "mcu-pilot/assets/pune_xhe_32k.sizes"), str(args.repeats)], text=True)
            runs[name].append(json.loads(text))
    import numpy as np
    a = np.fromfile(waveforms["baseline"], dtype="<f4").astype(np.float64)
    b = np.fromfile(waveforms["candidate"], dtype="<f4").astype(np.float64)
    if a.shape != b.shape or not len(a) or not np.isfinite(b).all():
        raise RuntimeError("invalid candidate PCM shape or nonfinite output")
    error = a - b
    error_energy = float(np.dot(error, error))
    snr = 10 * math.log10(float(np.dot(a, a)) / error_energy) if error_energy else None
    maximum = float(np.max(np.abs(error)))
    if error_energy and (snr < 100 or maximum > 1e-5):
        raise RuntimeError(f"candidate waveform failed accuracy gate: SNR {snr}, max error {maximum}")
    medians = {name: statistics.median(row["decode_median_ms"] for row in values) for name, values in runs.items()}
    report = {"platform": "host scalar O3; not target cycles", "pairs": args.pairs,
              "median_decode_ms": medians, "speedup": medians["baseline"] / medians["candidate"],
              "pcm_bit_exact": error_energy == 0, "pcm_difference_snr_db": snr,
              "pcm_maximum_absolute_error": maximum, "pcm_samples": len(a), "runs": runs}
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({key: value for key, value in report.items() if key != "runs"}, indent=2))


if __name__ == "__main__":
    main()
