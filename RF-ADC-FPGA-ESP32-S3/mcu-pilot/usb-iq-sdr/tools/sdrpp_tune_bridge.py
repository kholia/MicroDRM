#!/usr/bin/env python3
"""Mirror SDR++ Rigctl frequency to the Dream composite CDC tuning port."""

import argparse
import glob
import os
import select
import socket
import sys
import termios
import time
import tty


def open_cdc(explicit: str, pattern: str) -> tuple[int, str]:
    candidates = [explicit] if explicit else sorted(glob.glob(pattern))
    if not candidates:
        raise FileNotFoundError(f"no CDC port matches {pattern!r}")
    errors = []
    for path in candidates:
        try:
            fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            tty.setraw(fd)
            attrs = termios.tcgetattr(fd)
            attrs[4] = termios.B115200
            attrs[5] = termios.B115200
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
            return fd, path
        except OSError as error:
            errors.append(f"{path}: {error}")
    raise OSError("; ".join(errors))


def send_frequency(fd: int, frequency: int) -> None:
    if not 1000 <= frequency <= 14_999_000:
        raise ValueError("frequency must be between 1000 and 14999000 Hz")
    command = f"FREQ {frequency}\n".encode("ascii")
    written = os.write(fd, command)
    if written != len(command):
        raise OSError(f"short CDC write: {written}/{len(command)}")


def drain_cdc(fd: int) -> None:
    while select.select([fd], [], [], 0)[0]:
        try:
            data = os.read(fd, 4096)
        except BlockingIOError:
            return
        if not data:
            return
        for line in data.decode("ascii", errors="replace").splitlines():
            if line.startswith(("OK FREQ=", "ERR ")):
                print(f"S3: {line}", flush=True)


def rigctl_frequency(sock: socket.socket, pending: bytearray) -> int:
    sock.sendall(b"f\n")
    deadline = time.monotonic() + 1.0
    while b"\n" not in pending:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("SDR++ Rigctl frequency query timed out")
        readable, _, _ = select.select([sock], [], [], remaining)
        if not readable:
            continue
        data = sock.recv(4096)
        if not data:
            raise ConnectionError("SDR++ Rigctl connection closed")
        pending.extend(data)
    line, _, rest = pending.partition(b"\n")
    pending[:] = rest
    return int(round(float(line.strip())))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Mirror SDR++'s selected VFO frequency to FPGA tuning")
    parser.add_argument("--serial", default="",
                        help="explicit Dream CDC device path")
    parser.add_argument("--serial-glob", default="/dev/cu.usbmodem*",
                        help="CDC glob used when --serial is omitted")
    parser.add_argument("--rigctl-host", default="127.0.0.1")
    parser.add_argument("--rigctl-port", type=int, default=4532)
    parser.add_argument("--poll-ms", type=int, default=100)
    parser.add_argument("--frequency", type=int,
                        help="send one frequency and exit; do not use Rigctl")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    cdc, cdc_path = open_cdc(args.serial, args.serial_glob)
    print(f"Dream CDC: {cdc_path}", flush=True)
    try:
        if args.frequency is not None:
            send_frequency(cdc, args.frequency)
            time.sleep(0.1)
            drain_cdc(cdc)
            print(f"tuned FPGA request to {args.frequency} Hz", flush=True)
            return 0

        with socket.create_connection(
                (args.rigctl_host, args.rigctl_port), timeout=3.0) as rig:
            rig.setblocking(False)
            print(f"SDR++ Rigctl: {args.rigctl_host}:{args.rigctl_port}",
                  flush=True)
            pending = bytearray()
            last_frequency = None
            while True:
                frequency = rigctl_frequency(rig, pending)
                if frequency != last_frequency:
                    send_frequency(cdc, frequency)
                    print(f"SDR++ -> FPGA: {frequency} Hz", flush=True)
                    last_frequency = frequency
                drain_cdc(cdc)
                time.sleep(max(args.poll_ms, 20) / 1000.0)
    finally:
        os.close(cdc)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        raise SystemExit(130)
    except Exception as error:
        print(f"tune bridge: {error}", file=sys.stderr)
        raise SystemExit(1)
