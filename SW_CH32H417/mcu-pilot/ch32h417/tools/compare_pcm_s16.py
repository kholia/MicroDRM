#!/usr/bin/env python3
"""Quantify sample-level differences between two little-endian S16 PCM dumps."""

import argparse
from array import array
import math
from pathlib import Path
import sys


def read_s16(path: Path) -> array:
    data = path.read_bytes()
    if len(data) & 1:
        raise ValueError(f"{path}: odd byte count")
    samples = array("h")
    samples.frombytes(data)
    if sys.byteorder != "little":
        samples.byteswap()
    return samples


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--max-error", type=int,
                        help="fail if any absolute sample error exceeds this")
    args = parser.parse_args()
    reference = read_s16(args.reference)
    candidate = read_s16(args.candidate)
    if len(reference) != len(candidate):
        print(f"length mismatch: {len(reference)} vs {len(candidate)} samples",
              file=sys.stderr)
        return 1
    if not reference:
        print("empty PCM dumps", file=sys.stderr)
        return 1

    different = 0
    within_one = 0
    max_error = 0
    error_sq = 0
    signal_sq = 0
    candidate_sq = 0
    dot = 0
    first = []
    for index, (expected, actual) in enumerate(zip(reference, candidate)):
        error = actual - expected
        magnitude = abs(error)
        different += magnitude != 0
        within_one += magnitude <= 1
        max_error = max(max_error, magnitude)
        error_sq += error * error
        signal_sq += expected * expected
        candidate_sq += actual * actual
        dot += expected * actual
        if magnitude and len(first) < 8:
            first.append((index, expected, actual, error))
    count = len(reference)
    rms_error = math.sqrt(error_sq / count)
    signal_rms = math.sqrt(signal_sq / count)
    correlation = dot / math.sqrt(signal_sq * candidate_sq) if signal_sq and candidate_sq else 0.0
    snr = 10 * math.log10(signal_sq / error_sq) if error_sq else float("inf")
    print(f"samples={count} different={different} ({100 * different / count:.3f}%) "
          f"within_1_lsb={within_one} ({100 * within_one / count:.3f}%)")
    print(f"max_error={max_error} rms_error={rms_error:.6f} "
          f"signal_rms={signal_rms:.3f} error_snr_db={snr:.2f} "
          f"correlation={correlation:.9f}")
    for index, expected, actual, error in first:
        print(f"first_diff index={index} host={expected} board={actual} delta={error:+d}")
    return int(args.max_error is not None and max_error > args.max_error)


if __name__ == "__main__":
    raise SystemExit(main())
