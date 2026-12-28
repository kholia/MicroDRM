#!/usr/bin/env python3
"""Walk a stopped CH32 RV32 allocator arena dumped with wlink."""
import argparse
from pathlib import Path
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", type=Path)
    parser.add_argument("--base", required=True, type=lambda s: int(s, 0))
    args = parser.parse_args()
    data = args.dump.read_bytes()
    offset, previous, used, count = 0, 0, 0, 0
    while offset + 16 <= len(data):
        flags, before, after, site, phase, reserved = struct.unpack_from("<IIIHBB", data, offset)
        size = flags & ~1
        address = args.base + offset
        count += 1
        print(f"{address:#010x}: size={size} used={flags&1} previous={before:#010x} "
              f"next={after:#010x} site={site} phase={phase} reserved={reserved}")
        if (size < 16 or size % 16 or offset+16+size > len(data) or
                before != previous or (after and after != address+16+size)):
            raise SystemExit(f"corrupt allocator block at {address:#010x}")
        if flags & 1:
            used += size + 16
        if not after:
            if offset+16+size != len(data):
                raise SystemExit("last block does not cover the end of the arena")
            print(f"valid chain: {count} blocks, {used} charged bytes live")
            return
        previous, offset = address, after-args.base
    raise SystemExit("incomplete block chain")


if __name__ == "__main__":
    main()
