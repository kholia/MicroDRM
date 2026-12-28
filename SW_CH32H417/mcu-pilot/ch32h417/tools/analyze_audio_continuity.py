#!/usr/bin/env python3
"""Compare produced PCM time with the ADC clock in CH32 DRM console logs."""
import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--pcm-rate", type=int, default=32000)
    parser.add_argument("--adc-rate", type=int, default=2000000)
    parser.add_argument("--bank-samples", type=int, default=800)
    args = parser.parse_args()
    records = [dict(item.split("=", 1) for item in line.split() if "=" in item)
               for line in args.log.read_text(errors="replace").splitlines()
               if line.startswith("DRM ")]
    if len(records) < 2:
        parser.error("need at least two DRM status records")
    def number(record, field, index=0):
        return int(record[field].split("/")[index], 0)
    def delta(field, index=0):
        return (number(records[-1], field, index) - number(records[0], field, index)) & 0xffffffff
    # Reject a receiver restart; a modulo counter difference cannot repair a
    # new acquisition epoch. Individual 32-bit sample counters may wrap.
    if any(number(b, "seq") < number(a, "seq") for a, b in zip(records, records[1:])):
        parser.error("receiver restarted; analyze each uninterrupted interval separately")
    elapsed = delta("adc", 1) * args.bank_samples / args.adc_rate
    if elapsed <= 0:
        parser.error("ADC clock did not advance")
    audio = delta("aud", 4) / (2 * args.pcm_rate)
    result = {
        "log": str(args.log.resolve()), "status_records": len(records),
        "rf_seconds": elapsed, "produced_pcm_seconds": audio,
        "pcm_clock_coverage": audio / elapsed,
        "audio_superframes": delta("aud"),
        "good_audio_superframes": delta("aud", 1),
        "correct_access_units": delta("aud", 3),
        "iq_restarts": delta("iqr"),
        "fault_seen": any(number(record, "fault") != 0 for record in records),
        "locks": sorted({record["lock"] for record in records}),
    }
    if "aov" in records[0] and "aov" in records[-1]:
        result["audio_input_overruns"] = delta("aov")
    if "ucap" in records[0] and "ucap" in records[-1]:
        result["usb_sent_seconds"] = delta("ucap", 1) / args.pcm_rate
        result["usb_dropped_frames"] = delta("ucap", 2)
    rendered = json.dumps(result, indent=2) + "\n"
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end="")


if __name__ == "__main__":
    main()
