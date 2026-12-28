#!/usr/bin/env python3
"""Validate and compare Dream Q15 post-FFT OFDM wire captures."""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import struct
import sys
import zlib

HEADER = struct.Struct(">4sBBHIIHBBhHII")
CARRIER = struct.Struct(">hh")
F32_COMPLEX = struct.Struct(">ff")


def read_capture(path: pathlib.Path):
    frames = []
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while True:
            raw_header = stream.read(HEADER.size)
            if not raw_header:
                break
            if len(raw_header) != HEADER.size:
                raise ValueError("truncated header")
            digest.update(raw_header)
            (magic, version, encoding, header_bytes, sequence, sample_rate,
             count, mode, occupancy, time_correction, payload_bytes,
             payload_crc, header_crc) = HEADER.unpack(raw_header)
            if magic != b"DOFM" or version != 1 or encoding not in (1, 3, 4, 5):
                raise ValueError(f"frame {len(frames)} has an unsupported header")
            item = F32_COMPLEX if encoding == 5 else CARRIER
            if header_bytes != HEADER.size or payload_bytes != count * item.size:
                raise ValueError(f"frame {len(frames)} has inconsistent lengths")
            if zlib.crc32(raw_header[:28]) & 0xFFFFFFFF != header_crc:
                raise ValueError(f"frame {len(frames)} header CRC mismatch")
            payload = stream.read(payload_bytes)
            if len(payload) != payload_bytes:
                raise ValueError(f"frame {len(frames)} payload is truncated")
            digest.update(payload)
            if zlib.crc32(payload) & 0xFFFFFFFF != payload_crc:
                raise ValueError(f"frame {len(frames)} payload CRC mismatch")
            if sequence != len(frames):
                raise ValueError(f"non-contiguous sequence {sequence}")
            carriers = [item.unpack_from(payload, offset)
                        for offset in range(0, payload_bytes, item.size)]
            frames.append((sample_rate, mode, occupancy, time_correction,
                           carriers, encoding))
    if not frames:
        raise ValueError("capture contains no frames")
    return frames, digest.hexdigest()


def summary(path: pathlib.Path, frames, digest: str):
    components = [value for frame in frames for carrier in frame[4]
                  for value in carrier]
    return {
        "path": str(path),
        "sha256": digest,
        "frames": len(frames),
        "carriers": sum(len(frame[4]) for frame in frames),
        "sample_rates": sorted({frame[0] for frame in frames}),
        "robustness_modes": sorted({frame[1] for frame in frames}),
        "spectrum_occupancies": sorted({frame[2] for frame in frames}),
        "carrier_counts": sorted({len(frame[4]) for frame in frames}),
        "encodings": sorted({frame[5] for frame in frames}),
        "time_correction_range": [min(frame[3] for frame in frames),
                                  max(frame[3] for frame in frames)],
        "component_range": [min(components), max(components)],
    }


def compare(reference, candidate, tolerance: int):
    if len(reference) != len(candidate):
        raise ValueError(f"frame count differs: {len(reference)} != {len(candidate)}")
    mismatches = 0
    components = 0
    worst_error = 0
    for frame_index, (expected, actual) in enumerate(zip(reference, candidate)):
        if expected[:4] != actual[:4] or expected[5] != actual[5] or \
                len(expected[4]) != len(actual[4]):
            raise ValueError(f"frame {frame_index} metadata differs")
        for expected_carrier, actual_carrier in zip(expected[4], actual[4]):
            for expected_value, actual_value in zip(expected_carrier, actual_carrier):
                components += 1
                error = abs(expected_value - actual_value)
                worst_error = max(worst_error, error)
                if error > tolerance:
                    mismatches += 1
    return {
        "components": components,
        "mismatches": mismatches,
        "worst_lsb_error": worst_error,
        "lsb_tolerance": tolerance,
        "pass": mismatches == 0,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("reference", type=pathlib.Path)
    parser.add_argument("candidate", type=pathlib.Path, nargs="?")
    parser.add_argument("--tolerance", type=int, default=0)
    args = parser.parse_args()
    if args.tolerance < 0:
        parser.error("--tolerance must be non-negative")
    try:
        reference, reference_hash = read_capture(args.reference)
        result = {"reference": summary(args.reference, reference, reference_hash)}
        if args.candidate is not None:
            candidate, candidate_hash = read_capture(args.candidate)
            result["candidate"] = summary(args.candidate, candidate, candidate_hash)
            result["comparison"] = compare(reference, candidate, args.tolerance)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0 if result.get("comparison", {"pass": True})["pass"] else 1
    except (OSError, ValueError) as error:
        print(f"OFDM capture error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
