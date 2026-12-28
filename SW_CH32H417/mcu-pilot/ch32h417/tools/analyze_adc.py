#!/usr/bin/env python3
"""Report levels and RF peaks from a saved PA3 spectrum NPZ capture."""
import argparse
import json
from pathlib import Path
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--fft-size", type=int, default=16384)
    parser.add_argument("--band", action="append", help="frequency band in kHz: LOW:HIGH")
    args = parser.parse_args()
    with np.load(args.capture, allow_pickle=False) as archive:
        samples = archive["samples"]
        metadata = json.loads(str(archive["metadata_json"]))
    rate = metadata[0]["sample_rate_hz"]
    if any(item["sample_rate_hz"] != rate for item in metadata):
        raise ValueError("capture rates differ")
    n = args.fft_size
    if n < 2 or n & (n-1) or n > samples.shape[1]:
        parser.error("FFT size must be a power of two no longer than a frame")
    window = np.hanning(n)
    power = []
    for raw in samples:
        centered = raw.astype(float) - float(np.mean(raw))
        for start in range(0, len(raw)-n+1, n//2):
            power.append(abs(np.fft.rfft(centered[start:start+n]*window) *
                             (2/(2048*window.sum())))**2)
    power = np.mean(power, axis=0)
    power[[0, -1]] *= .25
    levels = 10*np.log10(np.maximum(power, 1e-30))
    frequencies = np.fft.rfftfreq(n, 1/rate)/1000
    print(f"{len(samples)} frames; rate={rate}; codes={samples.min()}..{samples.max()}; "
          f"mean={samples.mean():.2f}; std={samples.std():.2f}; "
          f"near-rail={np.count_nonzero((samples<=16)|(samples>=4079))}")
    bands = args.band or ["765:774", "778:787", "790:799", "791.5:792.5"]
    for spec in bands:
        low, high = map(float, spec.split(":"))
        indices = np.flatnonzero((frequencies>=low)&(frequencies<high))
        if not len(indices):
            raise ValueError(f"empty band {spec}")
        peak = indices[np.argmax(levels[indices])]
        print(f"{low:g}..{high:g} kHz: mean bin level={levels[indices].mean():.2f} dBFS; "
              f"peak={frequencies[peak]:.3f} kHz at {levels[peak]:.2f} dBFS")


if __name__ == "__main__":
    main()
