#!/usr/bin/env python3
"""Capture native CDC logs across firmware resets and USB re-enumeration."""
import argparse
import time
import serial

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--port", default="/dev/ttyACM0")
parser.add_argument("--seconds", type=float, default=60)
parser.add_argument("--log", required=True)
parser.add_argument("--profile", action="store_true", help="request a stage timing snapshot")
args = parser.parse_args()
deadline = time.monotonic() + args.seconds
last_summary = 0
last_fault = None
pending = bytearray()
connection = None
last_error = None
lines = 0
with open(args.log, "w", buffering=1) as log:
    try:
        while time.monotonic() < deadline:
            try:
                if connection is None:
                    connection = serial.Serial(args.port, 115200, timeout=.25,
                                               exclusive=True)
                    pending.clear()
                    last_error = None
                    print("connected", args.port, flush=True)
                    connection.write(b"~s")
                    if args.profile:
                        connection.write(b"~p")
                pending.extend(connection.read(connection.in_waiting or 1))
                while b"\n" in pending:
                    raw, _, pending = pending.partition(b"\n")
                    line = raw.decode("utf-8", errors="replace").strip()
                    if not line:
                        continue
                    log.write(line + "\n")
                    lines += 1
                    if line.startswith(("EVENT", "PROFILE")):
                        print(line, flush=True)
                    elif line.startswith("DRM "):
                        fields = dict(item.split("=", 1) for item in line.split()
                                      if "=" in item)
                        fault = (fields.get("fault"), fields.get("iqr"),
                                 fields.get("iqwhy"))
                        now = time.monotonic()
                        if fault != last_fault or now - last_summary >= 10:
                            print(" ".join(f"{key}={fields[key]}" for key in
                                  ("seq", "boot", "fault", "iqr", "iqwhy", "rf",
                                   "lock", "acq", "snr", "adc", "ar", "av", "aud", "iqq", "pcm", "cpu")
                                  if key in fields), flush=True)
                            last_summary = now
                            last_fault = fault
            except (serial.SerialException, OSError) as exc:
                error = str(exc)
                if error != last_error:
                    print("serial:", error, flush=True)
                    last_error = error
                if connection is not None:
                    connection.close()
                    connection = None
                time.sleep(.25)
    finally:
        if connection is not None:
            connection.close()
print(f"captured {lines} lines to {args.log}", flush=True)
