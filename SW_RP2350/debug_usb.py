#!/usr/bin/env python3
"""Capture MicroDRM's debug CDC port and reconnect after a USB reset."""

import argparse
from datetime import datetime
from pathlib import Path
import sys
import time

import serial


def debug_ports(directory=Path("/dev/serial/by-id")):
    # The audio receiver uses control interface 4. Recovery omits UAC,
    # so the diagnostic control interface is 2 for that product.
    products = (
        ("MicroDRM", "DRM_Audio_CAT", "04"),
        ("Lionel_receiver", "DRM_Audio_CAT", "04"),
        ("MicroDRM", "DRM_USB_Recovery", "02"),
    )
    return sorted(
        path for vendor, product, number in products
        for path in directory.glob(f"usb-{vendor}_*_{product}_*-if{number}*")
        if path.name.endswith((f"-if{number}", f"-if{number}-port0")) and path.exists()
    )


def capture(path):
    last_event = None
    explicit_port = path is not None

    def report(event):
        nonlocal last_event
        if event != last_event:
            now = datetime.now().astimezone().isoformat(timespec="seconds")
            print(f"[{now}] {event}", flush=True)
            last_event = event

    while True:
        if not explicit_port and path is not None and not path.exists():
            path = None
        if path is None:
            ports = debug_ports()
            if len(ports) > 1:
                raise RuntimeError("multiple receivers found; select a debug symlink with --port")
            if ports:
                path = ports[0]
        if path is None or not path.exists():
            report(f"Waiting for {path or 'the MicroDRM debug port'}")
            time.sleep(0.5)
            continue
        try:
            with serial.Serial(str(path), 115200, timeout=0.5, exclusive=True) as link:
                report(f"Connected {path} ({path.resolve()})")
                while True:
                    block = link.read(min(4096, max(1, link.in_waiting)))
                    if block:
                        sys.stdout.buffer.write(block)
                        sys.stdout.buffer.flush()
        except (serial.SerialException, OSError) as exc:
            report(f"Debug port disconnected: {exc}")
            time.sleep(0.5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path,
                        help="debug serial device path (default: auto-detect the stable Linux symlink)")
    args = parser.parse_args()
    try:
        capture(args.port)
    except KeyboardInterrupt:
        pass
    except RuntimeError as exc:
        parser.exit(1, f"{exc}\n")


if __name__ == "__main__":
    main()
