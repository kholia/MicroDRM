#!/usr/bin/env python3
"""Benchmark a scalar MCU FFmpeg build; timing excludes fixture I/O and hashing."""
import argparse
import json
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ffmpeg-build", type=Path, required=True)
    parser.add_argument("--ffmpeg-source", type=Path)
    parser.add_argument("--repeats", type=int, default=21)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    source = (args.ffmpeg_source or root.parent / "ffmpeg").resolve()
    build = args.ffmpeg_build.resolve()
    binary = build / "ch32-codec-benchmark"
    subprocess.run(["c++", "-O3", "-g", f"-I{source}", f"-I{build}",
        str(root / "mcu-pilot/ch32h417/tests/ffmpeg_codec_benchmark.cpp"),
        str(root / "mcu-pilot/ch32h417/tests/ffmpeg_mcu_sbr_host.cpp"),
        str(build / "libavcodec/libavcodec.a"), str(build / "libavutil/libavutil.a"),
        "-pthread", "-lm", "-o", str(binary)], check=True)
    result = subprocess.check_output([str(binary), str(root / "mcu-pilot/assets/pune_xhe_32k.raw"),
                                     str(root / "mcu-pilot/assets/pune_xhe_32k.sizes"), str(args.repeats)], text=True)
    report = json.loads(result)
    report["ffmpeg_build"] = str(build)
    report["timing_platform"] = "host; not MCU cycle measurements"
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
