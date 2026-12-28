#!/usr/bin/env python3
"""Check real firmware relinking after a recursive FFmpeg archive update.

Builds/packages the split receiver twice, touching only its codec build stamp
between runs. It neither edits codec sources nor flashes the board.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    build = args.build_dir.resolve()
    elf = build / "dream-ch32h417-v5f.elf"
    image = build / "dream-ch32h417-live.bin"
    stamp = build / "ffmpeg-ch32/.built"
    if not all(path.is_file() for path in (elf, image, stamp)):
        parser.error("build the split FFmpeg receiver in this directory first")
    command = ["make", f"-j{args.jobs}", "build-ch32h417", "V3F_DDC=1",
               f"CH32_BUILD_DIR={build}"]
    with args.log.open("w") as log:
        subprocess.run(command, cwd=root, stdout=log,
                       stderr=subprocess.STDOUT, check=True)
        before = elf.stat().st_mtime_ns
        digest = hashlib.sha256(image.read_bytes()).digest()
        subprocess.run(command, cwd=root, stdout=log,
                       stderr=subprocess.STDOUT, check=True)
        if elf.stat().st_mtime_ns != before:
            raise RuntimeError("unchanged build unnecessarily relinked")
        stamp.touch()
        subprocess.run(command, cwd=root, stdout=log,
                       stderr=subprocess.STDOUT, check=True)
        if elf.stat().st_mtime_ns <= before:
            raise RuntimeError("updated codec stamp did not relink firmware")
        if hashlib.sha256(image.read_bytes()).digest() != digest:
            raise RuntimeError("same codec archive changed binary content")
    print("PASS: unchanged build preserves ELF; updated codec stamp relinks; "
          "packaged binary is identical")


if __name__ == "__main__":
    main()
