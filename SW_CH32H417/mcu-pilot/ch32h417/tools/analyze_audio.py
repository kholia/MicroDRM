#!/usr/bin/env python3
"""Inspect a captured stereo S16 WAV; optionally verify the hardware test tone."""
import argparse
import math
import struct
import wave


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav")
    parser.add_argument("--test-tone", action="store_true")
    args = parser.parse_args()
    with wave.open(args.wav, "rb") as source:
        if source.getnchannels() != 2 or source.getsampwidth() != 2:
            raise SystemExit("Expected stereo signed 16-bit PCM")
        rate = source.getframerate()
        frames = source.getnframes()
        data = source.readframes(frames)
    if len(data) != frames * 4 or frames == 0:
        raise SystemExit("Empty or truncated WAV")
    peak = [0, 0]
    square = [0, 0]
    nonzero = 0
    mismatches = 0
    for index, pair in enumerate(struct.iter_unpack("<hh", data)):
        for channel, sample in enumerate(pair):
            peak[channel] = max(peak[channel], abs(sample))
            square[channel] += sample * sample
            nonzero += sample != 0
        if args.test_tone:
            phase = index % 32
            expected = ((phase if phase < 16 else 31 - phase) - 8) * 1000
            mismatches += pair != (expected, -expected)
    print(f"{frames / rate:.3f}s, {rate} Hz stereo S16, frames={frames}, "
          f"peak={peak}, RMS={[round(math.sqrt(s / frames), 2) for s in square]}, "
          f"nonzero samples={nonzero}")
    if args.test_tone:
        if rate != 32000 or mismatches:
            raise SystemExit(f"Test waveform FAILED: mismatched stereo frames={mismatches}")
        print(f"Test waveform matches all {frames} stereo frames exactly.")


if __name__ == "__main__":
    main()
