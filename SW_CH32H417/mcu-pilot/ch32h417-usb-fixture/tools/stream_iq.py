#!/usr/bin/env python3
"""Stream a stereo 48-kHz S16 IQ WAV to the V5 decoder and check its PCM hash."""

import argparse
import contextlib
import queue
import struct
import sys
import threading
import time
import wave

import serial


def read_line(port, deadline):
    line = bytearray()
    while time.monotonic() < deadline:
        byte = port.read(1)
        if not byte:
            continue
        if byte == b"\n":
            return line.decode("ascii", errors="replace")
        if len(line) >= 1024:
            raise RuntimeError("device response exceeds 1024 bytes")
        line.extend(byte)
    raise TimeoutError("timed out waiting for device response")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("device", help="native USB CDC port, not WCH-Link")
    parser.add_argument("wav", help="stereo 48-kHz S16 IQ WAV")
    parser.add_argument("--backend", choices=("fdk", "ffmpeg"), default="fdk",
                        help="decoder built into the flashed fixture image")
    parser.add_argument("--expect-hash", help="backend-specific host PCM FNV-1a hash")
    parser.add_argument("--expect-samples", type=int,
                        help="PCM sample count from the selected host oracle")
    parser.add_argument("--expect-rate", type=int,
                        help="PCM sample rate from the selected host oracle")
    parser.add_argument("--no-compare", action="store_true",
                        help="print device result without the full-WAV oracle check")
    parser.add_argument("--pcm-dump", help="save the diagnostic PCM window as raw S16LE")
    parser.add_argument("--dump-start", type=int, default=3670016,
                        help="first interleaved PCM sample to dump (default: late AU 338 window)")
    parser.add_argument("--stop-after-dump", action="store_true",
                        help="stop after the entire diagnostic PCM window arrives")
    parser.add_argument("--stop-after-au", type=int,
                        help="stop after AU_BYTES for this access-unit index")
    parser.add_argument("--stop-after-bench", action="store_true",
                        help="stop streaming after the hardware microbenchmarks")
    args = parser.parse_args()
    if args.stop_after_dump and not args.pcm_dump:
        parser.error("--stop-after-dump requires --pcm-dump")
    if args.dump_start != 3670016 and not args.pcm_dump:
        parser.error("--dump-start requires --pcm-dump")
    if args.dump_start < 0 or args.dump_start > 0xFFFFFFFF - 262144:
        parser.error("--dump-start is outside the 32-bit PCM range")
    if not args.no_compare and args.backend == "ffmpeg" and (
            args.expect_hash is None or args.expect_samples is None or
            args.expect_rate is None):
        parser.error("FFmpeg requires --expect-hash, --expect-samples and "
                     "--expect-rate from its host oracle, or --no-compare")
    if args.expect_hash is None and args.backend == "fdk":
        args.expect_hash = "fbd28a1bcd5924db"
    if args.expect_samples is None and args.backend == "fdk":
        args.expect_samples = 5443584
    if args.expect_rate is None and args.backend == "fdk":
        args.expect_rate = 48000
    expected_hash = (args.expect_hash.lower().removeprefix("0x")
                     if args.expect_hash is not None else None)
    if expected_hash is not None and (
            len(expected_hash) != 16 or
            any(c not in "0123456789abcdef" for c in expected_hash)):
        parser.error("--expect-hash must be a 16-digit hexadecimal FNV-1a hash")

    with wave.open(args.wav, "rb") as wav:
        if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate(),
                wav.getcomptype()) != (2, 2, 48000, "NONE"):
            raise ValueError("expected uncompressed stereo 48-kHz S16 IQ WAV")
        total = wav.getnframes() * wav.getnchannels() * wav.getsampwidth()
        if total == 0 or total > 0xFFFFFFFF:
            raise ValueError("empty or oversized IQ WAV")

        with serial.Serial(args.device, 115200, timeout=0.5,
                           write_timeout=60) as port, (
                open(args.pcm_dump, "wb") if args.pcm_dump else
                contextlib.nullcontext()) as dump_file:
            if args.pcm_dump and args.dump_start != 3670016:
                port.write(struct.pack("<4sIII", b"IQF3", total, 48000,
                                       args.dump_start))
            else:
                port.write(struct.pack("<4sII", b"IQF2" if args.pcm_dump else b"IQF1",
                                       total, 48000))
            response = read_line(port, time.monotonic() + 10)
            if response != "ACK1":
                raise RuntimeError(f"unexpected handshake: {response!r}")
            response = read_line(port, time.monotonic() + 10)
            if response != "START":
                raise RuntimeError(f"decoder did not start: {response!r}")
            print(f"Streaming {total:,} IQ bytes over {args.device}", flush=True)

            events = queue.Queue()
            stop_reader = threading.Event()
            dump_complete = threading.Event()
            au_complete = threading.Event()
            bench_complete = threading.Event()
            dump_bytes = [0]
            ddc_begin_time = [None]

            def read_events():
                line = bytearray()
                while not stop_reader.is_set():
                    byte = port.read(1)
                    if not byte:
                        continue
                    if byte == b"\n":
                        event = line.decode("ascii", errors="replace")
                        print(f"DEVICE {event}", flush=True)
                        if event == "DDC_BEGIN":
                            ddc_begin_time[0] = time.monotonic()
                        elif event.startswith("DDC_BENCH ") and ddc_begin_time[0] is not None:
                            print(f"DDC wall time: {time.monotonic() - ddc_begin_time[0]:.3f} s", flush=True)
                        elif event.startswith("CORE_RAM_BENCH "):
                            bench_complete.set()
                        events.put(event)
                        line.clear()
                        if event.startswith("AU_BYTES ") and args.stop_after_au is not None:
                            fields = dict(item.split("=", 1)
                                          for item in event.split()[1:])
                            if int(fields["index"]) == args.stop_after_au:
                                au_complete.set()
                        if event.startswith("PCM_DUMP "):
                            fields = dict(item.split("=", 1)
                                          for item in event.split()[1:])
                            remaining = int(fields["bytes"])
                            while remaining:
                                block = port.read(min(4096, remaining))
                                if not block:
                                    continue
                                dump_file.write(block)
                                remaining -= len(block)
                                dump_bytes[0] += len(block)
                            if dump_bytes[0] == 524288:
                                dump_file.flush()
                                dump_complete.set()
                    elif len(line) < 1024:
                        line.extend(byte)

            reader = threading.Thread(target=read_events, daemon=True)
            reader.start()

            def check_panic():
                pending = []
                while True:
                    try:
                        event = events.get_nowait()
                    except queue.Empty:
                        break
                    if event.startswith("PANIC"):
                        raise RuntimeError(event)
                    pending.append(event)
                for event in pending:
                    events.put(event)

            sent = 0
            next_progress = 1024 * 1024
            while sent < total:
                chunk = wav.readframes(min(1024, (total - sent) // 4))
                if not chunk:
                    raise EOFError(f"WAV ended at {sent:,} of {total:,} bytes")
                port.write(chunk)
                sent += len(chunk)
                check_panic()
                if args.stop_after_dump and dump_complete.is_set():
                    print(f"PCM dump complete: {dump_bytes[0]:,} bytes", flush=True)
                    stop_reader.set()
                    return 0
                if au_complete.is_set():
                    print(f"AU {args.stop_after_au} captured", flush=True)
                    stop_reader.set()
                    return 0
                if args.stop_after_bench and bench_complete.is_set():
                    stop_reader.set()
                    return 0
                if sent >= next_progress:
                    print(f"  {sent:,}/{total:,} bytes", flush=True)
                    next_progress += 1024 * 1024
            port.flush()

            performance = None
            ddc_benchmark = None
            deadline = time.monotonic() + 600
            while time.monotonic() < deadline:
                try:
                    response = events.get(timeout=1)
                except queue.Empty:
                    continue
                if response.startswith("PANIC"):
                    raise RuntimeError(response)
                if response.startswith("PERF "):
                    performance = dict(item.split("=", 1)
                                       for item in response.split()[1:])
                if response.startswith("DDC_BENCH "):
                    ddc_benchmark = dict(item.split("=", 1)
                                         for item in response.split()[1:])
                if response.startswith("RESULT "):
                    break
            else:
                raise TimeoutError("timed out waiting for device result")
            stop_reader.set()
            fields = dict(item.split("=", 1) for item in response.split()[1:])
            if fields.get("backend") != args.backend:
                raise RuntimeError("firmware backend mismatch: expected "
                                   f"{args.backend}, got {fields.get('backend')!r}")
            if performance is not None:
                def joined_counter(prefix):
                    return (int(performance[prefix + "_hi"], 16) << 32 |
                            int(performance[prefix + "_lo"], 16))

                clock_hz = int(performance["core_hz"])
                input_pairs = int(performance["input_pairs"])
                budget = clock_hz * input_pairs / 48000
                active = joined_counter("active")
                print(f"V5 compute: {active / budget:.3f}x realtime "
                      f"({100 * (1 - active / budget):.1f}% fixture-only headroom)")
                if ddc_benchmark is not None:
                    ddc_cycles = (int(ddc_benchmark["cycles_hi"], 16) << 32 |
                                  int(ddc_benchmark["cycles_lo"], 16))
                    ddc_per_block = ddc_cycles / int(ddc_benchmark["blocks"])
                    ddc_fraction = ddc_per_block * 2500 / clock_hz
                    print(f"V5 synthetic 5-Msps DDC stress: {ddc_fraction:.3f}x "
                          f"(avg {ddc_per_block:,.0f} cycles/2,000 RF samples; "
                          f"max {int(ddc_benchmark['max_cycles']):,}; "
                          f"deadline {clock_hz // 2500:,}; not the live "
                          f"2-Msps/stride-8 DDC budget)")
            checks = {
                "result": "0",
                "input_bytes": str(total),
                "integrity": "00000000/00000000",
            }
            if "heap_fail" in fields:
                checks["heap_fail"] = "0/0"
            if not args.no_compare:
                checks.update({
                    "pcm_samples": str(args.expect_samples),
                    "rate": str(args.expect_rate),
                    "channels": "2",
                    "hash": expected_hash,
                })
            mismatches = [(key, fields.get(key), value)
                          for key, value in checks.items()
                          if fields.get(key, "").lower() != value.lower()]
            if mismatches:
                for key, actual, wanted in mismatches:
                    print(f"MISMATCH {key}: got {actual!r}, expected {wanted!r}",
                          file=sys.stderr)
                return 1
            if args.no_compare:
                print("PASS: V5 completed without decoder or allocator errors; "
                      "PCM was not compared")
            else:
                print("PASS: V5 PCM hash and sample count match the host oracle")
            return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError, TimeoutError, EOFError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(2)
