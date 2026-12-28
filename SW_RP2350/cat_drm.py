#!/usr/bin/env python3
"""Tune the USB CAT receiver or request USB BOOTSEL for a firmware update."""

import argparse
from decimal import Decimal, InvalidOperation
import math
import time

import serial


class IncompleteReply(RuntimeError):
    pass


def medium_wave_hz(value):
    try:
        khz = Decimal(value)
        if khz.is_finite() and 520 <= khz <= 1710:
            hz = khz * 1000
            if hz == int(hz):
                return int(hz)
    except InvalidOperation:
        pass
    raise argparse.ArgumentTypeError("frequency must be 520–1710 kHz in whole Hz")


def read_reply(link, command):
    wire = link.read_until(b"\n", 64)
    if not wire.endswith(b"\n"):
        raise IncompleteReply(f"incomplete SimpleCAT reply to {command!r} ({wire!r})")
    reply = wire.decode("utf-8").rstrip("\r\n")
    if reply == "ERR PSRAM":
        raise RuntimeError("receiver could not use its PSRAM for DRM")
    if reply.startswith("ERR"):
        raise RuntimeError(f"receiver rejected {command}: {reply}")
    return reply


def request(link, command):
    link.write(command.encode("ascii") + b"\r")
    return read_reply(link, command)


def drm_status(link, expected_profile, expected_hz, *, after_missing_ack=False):
    reply = request(link, "DRM")
    if after_missing_ack and reply == "OK":
        reply = read_reply(link, "DRM")
    fields = reply.split(maxsplit=4)
    if len(fields) < 4 or fields[0] != "DRM" or fields[1] != expected_profile:
        raise RuntimeError(f"no valid DRM status ({reply!r})")
    _, _, hz, locked, *service = fields
    if int(hz) != expected_hz:
        raise RuntimeError(f"receiver reported {hz} Hz instead of {expected_hz} Hz")
    if locked not in ("0", "1"):
        raise RuntimeError(f"invalid DRM lock field ({locked!r})")
    return locked == "1", service[0] if service else ""


def tune_drm(link, profile, hz):
    try:
        reply = request(link, f"DRM {profile} {hz}")
    except IncompleteReply as missing_ack:
        # The receiver may have applied the tune before losing the reply.
        # Verify the setting with a read-only query to preserve acquisition.
        try:
            return drm_status(link, profile, hz, after_missing_ack=True)
        except (ValueError, RuntimeError) as status_error:
            raise RuntimeError(f"{missing_ack}; could not verify tuning: {status_error}") from status_error
    if reply != "OK":
        raise RuntimeError(f"unexpected tune reply ({reply!r})")
    return drm_status(link, profile, hz)


def receiver_stats(link, command):
    fields = request(link, command).split()
    if len(fields) != 7 or fields[0] != command:
        return None
    try:
        return tuple(int(field, 16) for field in fields[1:])
    except ValueError:
        return None


def counter_delta(before, after):
    return ((new - old) & 0xFFFF_FFFF for old, new in zip(before, after))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/ttyACM0", help="USB CDC serial port (default: /dev/ttyACM0)")
    parser.add_argument("--bootsel", action="store_true", help="reboot the CAT device into USB BOOTSEL")
    parser.add_argument("--khz", type=medium_wave_hz, default="1000", dest="hz", metavar="KHZ",
                        help="DRM carrier in kHz (default: 1000)")
    parser.add_argument("--mode", choices=["a", "b"], default="b",
                        help="receiver profile: wide Mode A or centered Mode B (default: b)")
    parser.add_argument("--wait-lock", type=float, default=0, metavar="SECONDS",
                        help="poll for DRM lock for up to this many seconds")
    args = parser.parse_args()
    if not math.isfinite(args.wait_lock) or args.wait_lock < 0:
        parser.error("--wait-lock must be a nonnegative number of seconds")

    try:
        if args.bootsel:
            with serial.Serial(args.port, 1200) as link:
                link.dtr = False
            print("Requested USB BOOTSEL. Copy the UF2 to the RP2350 drive when it appears.")
            return 0
        with serial.Serial(args.port, 115200, timeout=2, write_timeout=2) as link:
            profile = args.mode.upper()
            locked, service = tune_drm(link, profile, args.hz)
            progress = []
            before = capture_before = None
            if not locked and args.wait_lock:
                before = receiver_stats(link, "STATS")
                capture_before = receiver_stats(link, "ADC")
            deadline = time.monotonic() + args.wait_lock
            if not locked and args.wait_lock:
                print(f"Tuned to {args.hz / 1000:g} kHz DRM. Waiting for lock.", flush=True)
            while not locked and (remaining := deadline - time.monotonic()) > 0:
                time.sleep(min(0.5, remaining))
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                link.timeout = min(2, remaining)
                try:
                    locked, service = drm_status(link, profile, args.hz)
                except IncompleteReply:
                    if time.monotonic() >= deadline:
                        break
                    raise
            if not locked and args.wait_lock:
                link.timeout = 2
                after = receiver_stats(link, "STATS") if before is not None else None
                if before is not None and after is not None:
                    blocks, faults, drops = counter_delta(before[:3], after[:3])
                    fac, sdc, msc = after[3:]
                    progress.append(
                        f"I/Q blocks={blocks} capture faults={faults} drops={drops} | "
                        f"FAC={fac} SDC={sdc} MSC={msc}"
                    )
                capture_after = receiver_stats(link, "ADC") if capture_before is not None else None
                if capture_before is not None and capture_after is not None:
                    conversions, fifo, dma, ring, stalls = counter_delta(capture_before[1:], capture_after[1:])
                    progress.append(
                        f"ADC={capture_after[0]} sps conversion errors={conversions} "
                        f"FIFO={fifo} DMA={dma} ring={ring} stalls={stalls}"
                    )
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f"{args.port}: {error}\n")

    if locked:
        print(f"DRM locked at {args.hz / 1000:g} kHz" + (f" ({service})" if service else ""))
    elif args.wait_lock:
        print(f"Still searching at {args.hz / 1000:g} kHz after {args.wait_lock:g} s")
        for line in progress:
            print(line)
        return 2
    else:
        print(f"Tuned to {args.hz / 1000:g} kHz DRM. Searching for a signal.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
