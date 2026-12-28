#!/usr/bin/env python3
"""Replay identical CH32 IQ with channel estimators and save each log."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--decoder", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--heap-kib", type=int, default=1024)
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    summaries = []
    failed = False
    for mode in ("linear", "freq-wiener", "time-wiener", "wiener", "dft-wiener"):
        env = dict(os.environ, IQ_INPUT_USB="1", IQ_STATUS_TRACE="1",
                   IQ_VALIDATE_EACH_STATUS="1", IQ_CHANNEL_ESTIMATOR=mode)
        log_path = args.output_dir / f"{mode}.log"
        with log_path.open("w") as log:
            result = subprocess.run([str(args.decoder.resolve()),
                                     str(args.capture.resolve()),
                                     str(args.heap_kib)], env=env,
                                    stdout=log, stderr=subprocess.STDOUT)
        rows, final = [], None
        for line in log_path.read_text().splitlines():
            if line.startswith("IQ_STATUS "):
                rows.append(dict(re.findall(r"(\w+)=([^ ]+)", line)))
            elif line.startswith("IQ_PCM_HASH "):
                final = dict(re.findall(r"(\w+)=([^ ]+)", line))
        summary = dict(estimator=mode, status_reports=len(rows),
                       frame_good_reports=sum(row["lock"][1] == "3" for row in rows),
                       fac_good_reports=sum(row["lock"][2] == "3" for row in rows),
                       sdc_good_reports=sum(row["lock"][3] == "3" for row in rows),
                       return_code=result.returncode, final=final)
        summaries.append(summary)
        if result.returncode not in (0, 1) or final is None:
            failed = True
            summary["error"] = f"replay failed ({result.returncode}); see {log_path}"
            print(f"{mode}: {summary['error']}", flush=True)
            continue
        print(f"{mode}: frame good reports={summary['frame_good_reports']}, "
              f"FAC good reports={summary['fac_good_reports']}, "
              f"SDC good reports={summary['sdc_good_reports']}, "
              f"PCM samples={final['pcm_samples']}, heap peak={final['heap_peak']}",
              flush=True)
    (args.output_dir / "summary.json").write_text(json.dumps(summaries, indent=2) + "\n")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
