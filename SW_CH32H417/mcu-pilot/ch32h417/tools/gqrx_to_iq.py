#!/usr/bin/env python3
"""Resample GQRX complex-float32 IQ to contiguous 48 kHz stereo S16 IQ."""
import argparse
from pathlib import Path
import wave
import numpy as np
from scipy.signal import firwin, resample_poly


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--source-rate", type=int, default=912000)
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--shift-hz", type=float, default=0)
    parser.add_argument("--conjugate", action="store_true")
    args = parser.parse_args()
    rate = 48000
    if args.source_rate % rate or args.seconds <= 0:
        parser.error("source rate must be a multiple of 48000; seconds must be positive")
    factor = args.source_rate // rate
    if args.input.stat().st_size % 8:
        parser.error("complex float32 file has a partial IQ sample")
    raw = np.memmap(args.input, dtype="<c8", mode="r")
    count = min(len(raw), int(args.seconds * args.source_rate))
    count -= count % factor
    # Enough overlap on both sides for a continuous zero-phase polyphase FIR.
    # Positions and overlap are multiples of the decimation ratio, so each
    # block retains the same output sample phase as a one-shot conversion.
    overlap = factor * 64
    taps = firwin(2 * factor * 32 + 1, 21000, fs=args.source_rate, window=("kaiser", 10))

    def blocks():
        for start in range(0, count, args.source_rate):
            end = min(start + args.source_rate, count)
            left, right = max(0, start - overlap), min(count, end + overlap)
            values = np.asarray(raw[left:right])
            if not np.isfinite(values).all():
                raise ValueError("non-finite float32 IQ samples")
            if args.conjugate:
                values = values.conj()
            if args.shift_hz:
                positions = np.arange(left, right, dtype=np.float64)
                values = values * np.exp(2j * np.pi * args.shift_hz * positions / args.source_rate)
            converted = resample_poly(values, 1, factor, window=taps)
            first = (start - left) // factor
            yield converted[first:first + (end - start) // factor]

    peak = max((max(float(abs(b.real).max()), float(abs(b.imag).max())) for b in blocks()), default=0)
    if peak <= 0:
        parser.error("recording has no nonzero IQ")
    gain = 0.8 * 32767 / peak
    frames = 0
    with wave.open(str(args.output), "wb") as output:
        output.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        for block in blocks():
            pairs = np.column_stack((block.real, block.imag))
            output.writeframesraw(np.rint(pairs * gain).astype("<i2").tobytes())
            frames += len(block)
    print(f"Saved {frames / rate:.3f}s, {frames} contiguous IQ pairs; gain={gain:.9g}; source_peak={peak:.9g}")


if __name__ == "__main__":
    main()
