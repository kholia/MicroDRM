#!/usr/bin/env python3
"""Record the existing PulseAudio/PipeWire monitor feeding desktop DREAM.

This adds a recording client; it does not retune or stop the SDR application.
The output is the desktop demodulator's audio/IF, not raw RF IQ.
"""
import argparse
from pathlib import Path
import subprocess
import wave


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", default="Virtual0.monitor")
    parser.add_argument("--seconds", type=float, default=30)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.seconds <= 0:
        parser.error("--seconds must be positive")
    remaining = round(args.seconds * 48000) * 4
    command = ["parec", "--device=" + args.source, "--raw",
               "--format=s16le", "--rate=48000", "--channels=2"]
    process = subprocess.Popen(command, stdout=subprocess.PIPE)
    written = 0
    try:
        with wave.open(str(args.output), "wb") as output:
            output.setnchannels(2)
            output.setsampwidth(2)
            output.setframerate(48000)
            while remaining:
                data = process.stdout.read(min(remaining, 19200))
                if not data:
                    raise RuntimeError("desktop monitor stream ended early")
                output.writeframesraw(data)
                written += len(data)
                remaining -= len(data)
    finally:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        process.stdout.close()
    print(f"saved {written // 4} stereo frames from {args.source} to {args.output}")


if __name__ == "__main__":
    main()
