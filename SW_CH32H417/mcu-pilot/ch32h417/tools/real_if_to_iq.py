#!/usr/bin/env python3
"""Convert a 48 ksps real IF WAV into analytic stereo S16 IQ for replay."""
import argparse
from pathlib import Path
import wave

import numpy as np
from scipy.signal import hilbert


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--shift-hz", type=float, default=0)
    args = parser.parse_args()
    with wave.open(str(args.input)) as source:
        rate = source.getframerate()
        channels = source.getnchannels()
        if rate != 48000 or source.getsampwidth() != 2:
            parser.error("input must be 48 ksps signed 16-bit PCM")
        samples = np.frombuffer(source.readframes(source.getnframes()), "<i2")
        real = samples.reshape(-1, channels).astype(float).mean(axis=1)
    if len(real) == 0:
        parser.error("input is empty")
    iq = hilbert(real - real.mean())
    if args.shift_hz:
        iq *= np.exp(2j * np.pi * args.shift_hz * np.arange(len(iq)) / rate)
    pairs = np.column_stack((iq.real, iq.imag))
    gain = min(1.0, 32767 / max(float(abs(pairs).max()), 1.0))
    pairs = np.rint(pairs * gain).astype("<i2")
    with wave.open(str(args.output), "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(2)
        output.setframerate(rate)
        output.writeframes(pairs.tobytes())
    print(f"saved {len(iq)} analytic IQ pairs; gain={gain:.6f}; shift={args.shift_hz:g} Hz")


if __name__ == "__main__":
    main()
