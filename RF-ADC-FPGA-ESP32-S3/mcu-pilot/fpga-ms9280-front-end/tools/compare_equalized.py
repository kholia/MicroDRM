#!/usr/bin/env python3
"""Validate and compare Dream F32 equalized-cell wire captures."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import pathlib
import struct
import sys
import zlib

HEADER = struct.Struct(">4sBBHIIHBBhHII")
CELL = struct.Struct(">fff")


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
             count, mode, occupancy, symbol_id, payload_bytes, payload_crc,
             header_crc) = HEADER.unpack(raw_header)
            if magic != b"DOFM" or version != 1 or encoding != 2:
                raise ValueError(f"frame {len(frames)} has an unsupported header")
            if header_bytes != HEADER.size or payload_bytes != count * CELL.size:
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
            cells = [CELL.unpack_from(payload, offset)
                     for offset in range(0, payload_bytes, CELL.size)]
            frames.append((sample_rate, mode, occupancy, symbol_id, cells))
    if not frames:
        raise ValueError("capture contains no frames")
    return frames, digest.hexdigest()


def summary(path: pathlib.Path, frames, digest: str):
    values = [component for frame in frames for cell in frame[4] for component in cell]
    return {
        "path": str(path),
        "sha256": digest,
        "frames": len(frames),
        "cells": sum(len(frame[4]) for frame in frames),
        "sample_rates": sorted({frame[0] for frame in frames}),
        "robustness_modes": sorted({frame[1] for frame in frames}),
        "spectrum_occupancies": sorted({frame[2] for frame in frames}),
        "cell_counts": sorted({len(frame[4]) for frame in frames}),
        "symbol_id_range": [min(frame[3] for frame in frames),
                            max(frame[3] for frame in frames)],
        "finite": all(math.isfinite(value) for value in values),
        "component_range": [min(values), max(values)],
    }


def compare(reference, candidate, absolute: float, relative: float):
    if len(reference) != len(candidate):
        raise ValueError(f"frame count differs: {len(reference)} != {len(candidate)}")
    worst_absolute = 0.0
    worst_relative = 0.0
    mismatches = 0
    components = 0
    for frame_index, (expected, actual) in enumerate(zip(reference, candidate)):
        if expected[:4] != actual[:4] or len(expected[4]) != len(actual[4]):
            raise ValueError(f"frame {frame_index} metadata differs")
        for expected_cell, actual_cell in zip(expected[4], actual[4]):
            for expected_value, actual_value in zip(expected_cell, actual_cell):
                components += 1
                delta = abs(expected_value - actual_value)
                scale = max(abs(expected_value), abs(actual_value), 1.0e-20)
                ratio = delta / scale
                worst_absolute = max(worst_absolute, delta)
                worst_relative = max(worst_relative, ratio)
                if delta > absolute + relative * abs(expected_value):
                    mismatches += 1
    return {
        "components": components,
        "mismatches": mismatches,
        "worst_absolute_error": worst_absolute,
        "worst_relative_error": worst_relative,
        "absolute_tolerance": absolute,
        "relative_tolerance": relative,
        "pass": mismatches == 0,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("reference", type=pathlib.Path)
    parser.add_argument("candidate", type=pathlib.Path, nargs="?")
    parser.add_argument("--absolute", type=float, default=1.0e-3)
    parser.add_argument("--relative", type=float, default=1.0e-3)
    args = parser.parse_args()
    try:
        reference, reference_hash = read_capture(args.reference)
        result = {"reference": summary(args.reference, reference, reference_hash)}
        if args.candidate is not None:
            candidate, candidate_hash = read_capture(args.candidate)
            result["candidate"] = summary(args.candidate, candidate, candidate_hash)
            result["comparison"] = compare(reference, candidate,
                                             args.absolute, args.relative)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0 if result.get("comparison", {"pass": True})["pass"] else 1
    except (OSError, ValueError) as error:
        print(f"equalized capture error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
