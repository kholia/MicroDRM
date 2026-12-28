#!/usr/bin/env python3
"""Play or record MicroDRM USB audio on the Linux host."""

import argparse
from pathlib import Path
import shlex
import subprocess

USB_PRODUCTS = {
    "fruit-jam": "fruit_jam_drm_audio_cat",
    "core2350b": "core2350b2_drm_audio_cat",
}


def pactl(*args):
    return subprocess.run(
        ["pactl", *args], check=True, capture_output=True, text=True
    ).stdout


def receiver_source(name, board):
    products = USB_PRODUCTS.values() if board is None else (USB_PRODUCTS[board],)
    return name.startswith("alsa_input.usb-") and any(product in name.lower() for product in products)


def loopbacks(board):
    for line in pactl("list", "short", "modules").splitlines():
        fields = line.split("\t", 3)
        if len(fields) < 3 or fields[1] != "module-loopback":
            continue
        for arg in shlex.split(fields[2]):
            key, _, source = arg.partition("=")
            if key == "source" and receiver_source(source, board):
                yield fields[0], source
                break


def source_info(board):
    sources = [
        fields
        for line in pactl("list", "short", "sources").splitlines()
        if len(fields := line.split()) >= 2 and receiver_source(fields[1], board)
    ]
    if len(sources) != 1:
        selection = board or "MicroDRM"
        raise RuntimeError(f"expected one {selection} USB audio input, found {len(sources)}")
    return sources[0]


def start(board):
    source = source_info(board)[1]
    if any(existing == source for _, existing in loopbacks(board)):
        print("MicroDRM audio is already playing through a loopback.")
        return

    sink = pactl("get-default-sink").strip()
    module = pactl("load-module", "module-loopback", f"source={source}", f"sink={sink}").strip()
    print(f"MicroDRM audio routed to the default output (loopback {module}).")


def stop(board):
    modules = list(loopbacks(board))
    for module, _ in modules:
        pactl("unload-module", module)
    print("MicroDRM audio loopback stopped." if modules else "No MicroDRM loopback is active.")


def record(board, seconds, output):
    if seconds <= 0:
        raise ValueError("recording duration must be positive")
    fields = source_info(board)
    if len(fields) < 6 or not fields[4].endswith("ch") or not fields[5].endswith("Hz"):
        raise RuntimeError(f"could not read the sample rate and channel count for {fields[1]}")
    source = fields[1]
    channels = fields[4].removesuffix("ch")
    rate = fields[5].removesuffix("Hz")
    print(f"Recording {seconds} seconds at {rate} Hz to {output}", flush=True)
    try:
        return subprocess.run(
            [
                "ffmpeg", "-hide_banner", "-loglevel", "error", "-n",
                "-f", "pulse", "-sample_rate", rate, "-channels", channels, "-i", source,
                "-t", str(seconds), "-c:a", "pcm_s16le", "-f", "wav", str(output.absolute()),
            ],
            check=False,
        ).returncode
    except FileNotFoundError as error:
        raise RuntimeError("FFmpeg with PulseAudio input support is required to record a WAV") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["start", "stop", "record"])
    parser.add_argument("--board", choices=USB_PRODUCTS, help="Select a receiver by board")
    parser.add_argument("--seconds", type=int, default=30, help="WAV recording duration")
    parser.add_argument("--output", type=Path, default=Path("fruit-jam.wav"), help="WAV output path")
    args = parser.parse_args()
    try:
        if args.action == "start":
            start(args.board)
        elif args.action == "stop":
            stop(args.board)
        else:
            return record(args.board or "fruit-jam", args.seconds, args.output)
    except FileNotFoundError:
        parser.exit(1, "pactl is required. Run this on the Linux audio host.\n")
    except subprocess.CalledProcessError as error:
        parser.exit(1, f"pactl: {error.stderr.strip() or error}\n")
    except (RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
