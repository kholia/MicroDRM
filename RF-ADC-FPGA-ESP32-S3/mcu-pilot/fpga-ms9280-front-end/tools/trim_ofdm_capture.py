#!/usr/bin/env python3
"""Extract a contiguous DOFM capture range and resequence it from zero."""

import argparse
import pathlib
import struct
import zlib

HEADER = struct.Struct(">4sBBHIIHBBhHII")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--start", type=int, default=0)
    parser.add_argument("--count", type=int, required=True)
    args = parser.parse_args()
    if args.start < 0 or args.count <= 0:
        parser.error("--start must be non-negative and --count must be positive")

    written = 0
    with args.input.open("rb") as source, args.output.open("wb") as target:
        index = 0
        while True:
            raw = source.read(HEADER.size)
            if not raw:
                break
            if len(raw) != HEADER.size:
                raise SystemExit("truncated DOFM header")
            fields = list(HEADER.unpack(raw))
            payload = source.read(fields[10])
            if len(payload) != fields[10]:
                raise SystemExit("truncated DOFM payload")
            if fields[0] != b"DOFM" or zlib.crc32(payload) & 0xFFFFFFFF != fields[11]:
                raise SystemExit(f"invalid DOFM frame {index}")
            if args.start <= index < args.start + args.count:
                fields[4] = written
                fields[12] = 0
                header = HEADER.pack(*fields)
                fields[12] = zlib.crc32(header[:28]) & 0xFFFFFFFF
                target.write(HEADER.pack(*fields))
                target.write(payload)
                written += 1
            index += 1
    if written != args.count:
        raise SystemExit(f"requested {args.count} frames, found {written}")
    print(f"trim-ofdm start={args.start} frames={written} output={args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
