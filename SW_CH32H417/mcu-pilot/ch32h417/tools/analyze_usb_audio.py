#!/usr/bin/env python3
"""Inspect a captured S16 WAV and optionally save its waveform and JSON stats."""
import argparse
import json
from pathlib import Path
import wave

import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--plot", type=Path)
    args = parser.parse_args()
    with wave.open(str(args.wav), "rb") as stream:
        if stream.getsampwidth() != 2:
            parser.error("expected signed 16-bit PCM")
        rate, channels, frames = stream.getframerate(), stream.getnchannels(), stream.getnframes()
        samples = np.frombuffer(stream.readframes(frames), dtype="<i2").reshape(-1, channels)
    if not frames:
        parser.error("WAV contains no frames")
    values = samples.astype(np.float64)
    stats = {"file": str(args.wav.resolve()), "sample_rate": rate,
             "channels": channels, "frames": frames, "duration_seconds": frames / rate,
             "nonzero_samples": int(np.count_nonzero(samples)),
             "peak": int(np.abs(values).max()),
             "rms_per_channel": np.sqrt(np.mean(values ** 2, axis=0)).tolist(),
             "dc_per_channel": np.mean(values, axis=0).tolist(),
             "rail_samples": int(np.count_nonzero((samples == -32768) | (samples == 32767))),
             "channels_identical": bool(np.all(samples == samples[:, :1]))}
    if args.output:
        args.output.write_text(json.dumps(stats, indent=2) + "\n")
    if args.plot:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        figure, axis = plt.subplots(figsize=(10, 2.8), constrained_layout=True)
        axis.plot(np.arange(frames) / rate, values[:, 0] / 32768.0, linewidth=.5)
        axis.set(xlabel="Time (seconds)", ylabel="Amplitude / full scale",
                 title=f"CH32 USB PCM: {frames / rate:.3f} s, {rate} Hz, {channels} channels")
        axis.grid(alpha=.25)
        figure.savefig(args.plot, dpi=150)
        plt.close(figure)
    print(json.dumps(stats, indent=2))


if __name__ == "__main__":
    main()
