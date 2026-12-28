#!/usr/bin/env python3
"""Follow the S3 from its ROM port to the persistent composite CDC port."""

import argparse
import glob
import sys
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port-glob", default="/dev/cu.usbmodem*")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--timeout", type=float, default=45.0)
    args = parser.parse_args()

    deadline = time.monotonic() + args.timeout
    saw_ready = False
    banner_tail = bytearray()
    announced_wait = False
    while time.monotonic() < deadline:
        ports = sorted(glob.glob(args.port_glob))
        if not ports:
            if not announced_wait:
                print(f"waiting for {args.port_glob}; reset the ESP32-S3 now",
                      file=sys.stderr)
                announced_wait = True
            time.sleep(0.1)
            continue

        port = ports[0]
        try:
            device = serial.Serial(port, args.baud, timeout=0.1,
                                   exclusive=True)
        except (OSError, serial.SerialException):
            time.sleep(0.1)
            continue

        announced_wait = False
        print(f"capturing early console from {port}", file=sys.stderr)
        try:
            while time.monotonic() < deadline:
                try:
                    chunk = device.read(device.in_waiting or 1)
                except (OSError, serial.SerialException):
                    break
                if not chunk:
                    continue
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
                banner_tail.extend(chunk)
                if b"Dream CDC+UAC2 READY" in banner_tail:
                    saw_ready = True
                if len(banner_tail) > 64:
                    del banner_tail[:-64]
        finally:
            device.close()
        print("serial disconnected; waiting for composite CDC or a reboot",
              file=sys.stderr)
        time.sleep(0.1)

    if not saw_ready:
        print("no composite CDC ready banner captured", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
