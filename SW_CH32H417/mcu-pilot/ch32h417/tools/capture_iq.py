#!/usr/bin/env python3
"""Read a finite CH32IQ01 capture; reject faults, dropped frames and bad CRCs."""
import argparse
import struct
import time
import wave
import zlib

import serial


def read_exact(port, count):
    data = bytearray()
    deadline = time.monotonic() + 5
    while len(data) < count:
        block = port.read(count - len(data))
        if not block and time.monotonic() >= deadline:
            raise RuntimeError(f"capture timeout after {len(data)}/{count} bytes")
        data.extend(block)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/serial/by-id/usb-wch.cn_CH32H417-if00")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    pairs_total = 0
    with serial.Serial(args.port, 115200, timeout=.25, exclusive=True) as port:
        port.reset_input_buffer()
        port.write(b"c")
        with wave.open(args.output, "wb") as output:
            output.setnchannels(2)
            output.setsampwidth(2)
            output.setframerate(48000)
            expected = 0
            while True:
                magic, sequence, pairs, rate, tune, flags, crc = struct.unpack(
                    "<8s6I", read_exact(port, 32))
                if magic != b"CH32IQ01" or sequence != expected:
                    raise RuntimeError(f"invalid frame: {magic!r}, seq={sequence}, expected={expected}")
                if rate != 48000 or pairs > 512 or flags:
                    raise RuntimeError(f"invalid capture: rate={rate} pairs={pairs} flags=0x{flags:08x}")
                data = read_exact(port, pairs * 4)
                if zlib.crc32(data) != crc:
                    raise RuntimeError(f"CRC mismatch at frame {sequence}")
                if pairs == 0:
                    break
                output.writeframesraw(data)
                pairs_total += pairs
                expected += 1
                if expected % 100 == 0:
                    print(f"{pairs_total / rate:.2f}s, {pairs_total} pairs, tune={tune} Hz", flush=True)
    if not pairs_total:
        raise RuntimeError("empty capture")
    print(f"saved {pairs_total} contiguous IQ pairs to {args.output}")


if __name__ == "__main__":
    main()
