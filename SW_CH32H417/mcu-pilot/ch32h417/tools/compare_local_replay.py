#!/usr/bin/env python3
"""Compare paired local receiver replays, requiring identical PCM and decoder results."""
import argparse
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import time

STAGES = ("input", "input-resample", "frequency-sync", "time-sync", "ofdm-fft",
          "pilot-sync", "channel-estimate", "cell-demap", "fac-sdc-msc", "split",
          "utilize", "audio-worker", "pcm-output", "fec-metric", "fec-deinterleave",
          "fec-viterbi", "fec-reencode", "chan-time-interpolate", "chan-time-track",
          "chan-freq-interpolate", "chan-equalize", "chan-snr-stats", "audio-module",
          "xhe-codec", "audio-post", "msc-interleave", "msc-demux", "graph-init",
          "rf-input-wait", "pcm-wait")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iq", type=Path)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--heap-kib", type=int, default=896)
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error("repeats must be positive")
    env = dict(os.environ, IQ_INPUT_CHANNEL="3", IQ_AUDIO_SERVICE="0", IQ_PROFILE_TIMING="1")
    for key in ("IQ_PCM_DUMP", "IQ_STATUS_TRACE", "IQ_CONFIG_TRACE", "IQ_FFMPEG_AU_TRACE"):
        env.pop(key, None)
    results = {"baseline": [], "candidate": []}
    expected = None
    args.output.parent.mkdir(parents=True, exist_ok=True)
    for trial in range(-1, args.repeats):
        order = ("baseline", "candidate") if trial % 2 else ("candidate", "baseline")
        for name in order:
            started = time.perf_counter()
            result = subprocess.run([str(getattr(args, name).resolve()), str(args.iq.resolve()), str(args.heap_kib)],
                                    env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            elapsed = time.perf_counter() - started
            log = args.output.with_name(args.output.stem + f"-{name}-{trial}.log")
            log.write_text(result.stdout)
            summaries = re.findall(r"^IQ_PCM_HASH (.*)$", result.stdout, re.MULTILINE)
            if result.returncode or not summaries:
                raise RuntimeError(f"replay failed; inspect {log}")
            summary = dict(re.findall(r"(\w+)=([^ ]+)", summaries[-1]))
            comparable = {key: summary[key] for key in
                          ("pcm_samples", "pcm_nonzero", "pcm_peak", "hash", "audio", "lock", "iq_samples", "integrity")}
            if expected is None:
                expected = comparable
            if comparable != expected:
                raise RuntimeError(f"decoder/PCM mismatch in {log}: {comparable} != {expected}")
            stages = {STAGES[int(i)]: int(ns) for i, ns in
                      re.findall(r"HOST_PROFILE stage=(\d+) nanoseconds=(\d+)", result.stdout)}
            if not stages or not stages.get("channel-estimate"):
                raise RuntimeError("build both binaries with DREAM_CH32_HOST_TIMING=1")
            if trial >= 0:
                results[name].append({"wall_seconds": elapsed, "stage_nanoseconds": stages})
    medians = {}
    for name, trials in results.items():
        medians[name] = {stage: statistics.median(t["stage_nanoseconds"].get(stage, 0) for t in trials)
                         for stage in STAGES}
        medians[name]["exclusive-total"] = statistics.median(
            sum(t["stage_nanoseconds"].get(stage, 0) for stage in STAGES[:13]) for t in trials)
    report = {"platform": "host nanoseconds; target cycles not measured", "repeats": args.repeats,
              "identical_results": expected, "median_nanoseconds": medians,
              "speedup": {stage: medians["baseline"][stage] / medians["candidate"][stage]
                          for stage in medians["baseline"] if medians["candidate"][stage]},
              "runs": results}
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({"identical_results": expected,
        "speedup": {stage: report["speedup"].get(stage) for stage in
                    ("exclusive-total", "channel-estimate", "chan-time-interpolate", "chan-freq-interpolate", "xhe-codec")}}, indent=2))


if __name__ == "__main__":
    main()
