#!/usr/bin/env python3
"""Make a compact zero-IF CS8 fixture from the recorded 778 kHz SpyServer IQ."""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import subprocess
import tempfile

import numpy as np


INPUT_RATE = 192_000
DEFAULT_OUTPUT_RATE = 48_000
DRM_OFFSET_HZ = 4_999.82
DEFAULT_DURATION_SECONDS = 15


def sha256(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> None:
    pilot_dir = pathlib.Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "input",
        nargs="?",
        type=pathlib.Path,
        default=pilot_dir / "assets" / "spyserver-778k.iq192",
    )
    parser.add_argument("--output", type=pathlib.Path)
    parser.add_argument(
        "--output-rate",
        type=int,
        choices=(24_000, 48_000),
        default=DEFAULT_OUTPUT_RATE,
        help="Dream signal rate; 24 kHz is the experimental low-rate path",
    )
    parser.add_argument("--seconds", type=int, default=DEFAULT_DURATION_SECONDS)
    args = parser.parse_args()
    if args.seconds <= 0:
        raise SystemExit("--seconds must be positive")
    if args.output is None:
        args.output = (
            pilot_dir
            / "assets"
            / f"spyserver_778k_{args.output_rate // 1000}k.cs8"
        )

    raw = np.fromfile(args.input, dtype="<i2", count=args.seconds * INPUT_RATE * 2)
    if raw.size != args.seconds * INPUT_RATE * 2:
        raise SystemExit(f"short IQ recording: got {raw.size // 2} complex samples")
    iq = raw.reshape(-1, 2).astype(np.float32)
    angle = (2.0 * np.pi * DRM_OFFSET_HZ / INPUT_RATE) * np.arange(
        iq.shape[0], dtype=np.float32
    )
    cosine = np.cos(angle)
    sine = np.sin(angle)
    mixed = np.empty_like(iq)
    mixed[:, 0] = iq[:, 0] * cosine + iq[:, 1] * sine
    mixed[:, 1] = iq[:, 1] * cosine - iq[:, 0] * sine
    np.clip(np.rint(mixed), -32768, 32767, out=mixed)

    with tempfile.TemporaryDirectory(prefix="dream-spy-fixture-") as temp:
        mixed_path = pathlib.Path(temp) / "zero-if.iq192"
        resampled_path = pathlib.Path(temp) / "zero-if.iq48"
        mixed.astype("<i2").tofile(mixed_path)
        subprocess.run(
            [
                "ffmpeg",
                "-v",
                "error",
                "-y",
                "-f",
                "s16le",
                "-ar",
                str(INPUT_RATE),
                "-ac",
                "2",
                "-i",
                str(mixed_path),
                "-ar",
                str(args.output_rate),
                "-f",
                "s16le",
                str(resampled_path),
            ],
            check=True,
        )
        resampled = np.fromfile(resampled_path, dtype="<i2").astype(np.float32)

    scale = 120.0 / float(np.max(np.abs(resampled)))
    cs8 = np.clip(np.rint(resampled * scale), -127, 127).astype(np.int8)
    args.output.parent.mkdir(exist_ok=True)
    cs8.tofile(args.output)
    print(
        f"wrote {args.output} ({cs8.size // 2} complex samples, "
        f"{args.output.stat().st_size} bytes, sha256={sha256(args.output)})"
    )


if __name__ == "__main__":
    main()
