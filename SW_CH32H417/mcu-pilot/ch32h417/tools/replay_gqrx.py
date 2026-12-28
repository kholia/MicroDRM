#!/usr/bin/env python3
"""Replay a GQRX float32 IQ recording through the CH32 18 kHz receiver profile."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import wave


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, default=Path("ch32-18k-air-news-host.wav"))
    parser.add_argument("--build-dir", type=Path, default=Path("/tmp/ch32-wide-banked-host"))
    parser.add_argument("--ffmpeg-build", type=Path, required=True)
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--source-rate", type=int, default=912000)
    parser.add_argument("--service", type=int, choices=(0, 2), default=0)
    parser.add_argument("--heap-kib", type=int, default=896,
                        help="host allocation measurement; this is not board RAM capacity")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    build = args.build_dir.resolve()
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    iq = output.with_suffix(".iq.wav")
    pcm = output.with_suffix(".pcm")
    log = output.with_suffix(".log")
    subprocess.run([sys.executable, str(Path(__file__).with_name("gqrx_to_iq.py")),
                    str(args.input.expanduser().resolve()), str(iq),
                    "--seconds", str(args.seconds), "--source-rate", str(args.source_rate)], check=True)
    binary = build / "native-profile/iq-wav-hash"
    subprocess.run(["make", "-j4", "-C", str(root / "mcu-pilot/ch32h417"),
                    "AAC_BACKEND=ffmpeg", "WIDE_DRM=1", "MSC_ITERATIONS=0",
                    f"BUILD_DIR={build}", f"FFMPEG_CH32_HOST_BUILD={args.ffmpeg_build.resolve()}",
                    str(binary)], check=True)
    env = dict(os.environ, IQ_INPUT_CHANNEL="3", IQ_STATUS_TRACE="1",
               IQ_AUDIO_SERVICE=str(args.service), IQ_PCM_DUMP=str(pcm),
               IQ_PCM_DUMP_START="0", IQ_PCM_DUMP_SAMPLES="4294967295")
    with log.open("w") as report:
        result = subprocess.run([str(binary), str(iq), str(args.heap_kib)],
                                env=env, stdout=report, stderr=subprocess.STDOUT)
    text = log.read_text()
    summaries = re.findall(r"^IQ_PCM_HASH (.*)$", text, re.MULTILINE)
    if not summaries:
        raise RuntimeError(f"receiver failed ({result.returncode}); inspect {log}")
    stats = dict(re.findall(r"(\w+)=([^ ]+)", summaries[-1]))
    output.with_suffix(".json").write_text(json.dumps(stats, indent=2) + "\n")
    if result.returncode or int(stats.get("pcm_nonzero", "0")) == 0:
        raise RuntimeError(f"receiver produced no usable PCM; inspect {log}")
    with wave.open(str(output), "wb") as wav:
        wav.setparams((int(stats["channels"]), 2, int(stats["rate"]), 0, "NONE", "not compressed"))
        with pcm.open("rb") as source:
            while chunk := source.read(65536):
                wav.writeframesraw(chunk)
    print(f"Saved {output}; measured receiver status in {log}")


if __name__ == "__main__":
    main()
