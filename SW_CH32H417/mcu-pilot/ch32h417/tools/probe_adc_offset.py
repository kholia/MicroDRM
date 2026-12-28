#!/usr/bin/env python3
"""Capture/analyze same-boot PA3 and VREFINT with CAL_AUTO off/on.

Requires the spectrum image built with CH32_SPECTRUM_ADC_DC_PROBE=3 and
CH32_SPECTRUM_ADC_CAL_COMPARE=1. Frame sequences repeat PA3 off/on, then
VREFINT off/on. --timing uses mode 2; --rate uses mode 3. The framing/CRC
reader is shared with capture_spectrum.py. Buffered 3.5-cycle cases are
diagnostic negative controls below the documented 7.5-cycle buffer minimum.
"""
import argparse
from dataclasses import asdict
import json
from pathlib import Path
import sys

import numpy as np


TIMING_PROFILES = (
    ("PA3", 13.333333, 239.5, False),
    ("VREFINT", 13.333333, 239.5, True),  # TSVREFE forces the input buffer on.
    ("PA3", 80, 3.5, False),
    ("PA3", 80, 13.5, False),
    ("PA3", 80, 239.5, False),
    ("PA3", 80, 3.5, True),
    ("PA3", 80, 13.5, True),
    ("PA3", 13.333333, 239.5, True),
)


RATE_PROFILES = (2, 2, 3, 5, 6, 1)


def analyze(samples, metadata, timing=False, rate=False):
    rows = []
    for raw, info in zip(samples, metadata):
        raw = raw[:info["sample_count"]]
        condition = (info["sequence"] - 1) % (12 if rate else (16 if timing else 4))
        profile = RATE_PROFILES[condition // 2] if rate else condition // 2
        channel, clock, cycles, buffered = TIMING_PROFILES[profile]
        row = dict(info, channel=channel, adc_clock_mhz=clock,
                   sample_cycles=cycles, buffered=buffered,
                   profile=condition // 2, correction=bool(condition & 1), minimum=int(raw.min()),
                   maximum=int(raw.max()), mean=float(raw.mean()),
                   std=float(raw.std()))
        rows.append(row)
        print(f"seq={row['sequence']} {row['channel']:7} "
              f"CAL_AUTO={'on ' if row['correction'] else 'off'} "
              f"ADC={clock:g}MHz/{cycles:g}cy buf={int(buffered)} fs={info['sample_rate_hz']} "
              f"codes={row['minimum']}..{row['maximum']} "
              f"mean={row['mean']:.3f} std={row['std']:.3f}")
    for profile in sorted({r["profile"] for r in rows}):
        off = [r["mean"] for r in rows if r["profile"] == profile and not r["correction"]]
        on = [r["mean"] for r in rows if r["profile"] == profile and r["correction"]]
        if off and on:
            print(f"profile {profile}: mean on-minus-off={np.mean(on)-np.mean(off):.3f} codes")
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/serial/by-id/usb-wch.cn_CH32H417-if00")
    parser.add_argument("--captures", type=int)
    parser.add_argument("--timing", action="store_true", help="requires comparison image mode 2")
    parser.add_argument("--rate", action="store_true", help="requires comparison image mode 3")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--input-npz", type=Path)
    args = parser.parse_args()
    captures = args.captures if args.captures is not None else (16 if args.timing else 12)
    if args.rate and args.timing:
        parser.error("choose one comparison mode")
    if args.input_npz:
        with np.load(args.input_npz, allow_pickle=False) as archive:
            samples = archive["samples"]
            metadata = json.loads(str(archive["metadata_json"]))
            if "probe_kind" in archive:
                args.timing = str(archive["probe_kind"]) == "timing"
                args.rate = str(archive["probe_kind"]) == "rate"
    else:
        period = 12 if args.rate else (16 if args.timing else 4)
        if args.output is None or captures <= 0 or captures % period:
            parser.error(f"capture requires --output and a positive multiple of {period} --captures")
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] /
                               "stm32h743-spectrum" / "tools"))
        from capture_spectrum import FramedSerial
        import serial
        metadata, arrays = [], []
        with serial.Serial(args.port, 115200, timeout=.2,
                           write_timeout=2, exclusive=True) as port:
            port.reset_input_buffer()
            reader = FramedSerial(port, 5)
            for _ in range(captures):
                info, raw = reader.capture()
                if (info.sample_rate_hz, info.sample_count) not in (
                        ((10000, 512), (2000000, 16384)) if args.rate else ((10000, 512),)):
                    raise RuntimeError("wrong diagnostic firmware rate/count")
                if args.rate:
                    profile = ((info.sequence - 1) // 2) % 6
                    expected_rate = 10000 if profile in (0, 5) else 2000000
                    if info.sample_rate_hz != expected_rate:
                        raise RuntimeError("capture sequence does not match rate-probe firmware")
                if metadata and info.sequence != metadata[-1]["sequence"] + 1:
                    raise RuntimeError("noncontiguous capture sequence")
                metadata.append(asdict(info))
                arrays.append(raw)
        samples = np.zeros((len(arrays), max(len(raw) for raw in arrays)), dtype="<u2")
        for row, raw in zip(samples, arrays):
            row[:len(raw)] = raw
        np.savez_compressed(args.output, samples=samples,
                            metadata_json=json.dumps(metadata),
                            probe_revision=2,
                            probe_kind="rate" if args.rate else ("timing" if args.timing else "offset"))
    rows = analyze(samples, metadata, args.timing, args.rate)
    if args.output:
        args.output.with_suffix(".json").write_text(json.dumps(rows, indent=2) + "\n")


if __name__ == "__main__":
    main()
