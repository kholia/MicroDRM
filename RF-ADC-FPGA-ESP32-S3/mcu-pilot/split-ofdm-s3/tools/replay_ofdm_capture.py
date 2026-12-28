#!/usr/bin/env python3
"""Replay a Dream split-OFDM capture at its over-the-air symbol cadence."""

from __future__ import annotations

import socket
import struct
import sys
import time
import zlib
from pathlib import Path

HEADER_BYTES = 32
MAGIC = b"DOFM"
MAX_PAYLOAD = 24 * 1024


def symbol_period(mode: int) -> float:
    # DRM Modes A/B carry 15 symbols per 400 ms frame, Mode C carries 20,
    # and Mode D carries 24 (ETSI ES 201 980).
    return {0: 1.0 / 37.5, 1: 1.0 / 37.5, 2: 1.0 / 50.0, 3: 1.0 / 60.0}.get(
        mode, 1.0 / 37.5
    )


def read_frame(stream):
    header = stream.read(HEADER_BYTES)
    if not header:
        return None
    if len(header) != HEADER_BYTES or header[:4] != MAGIC:
        raise ValueError("truncated or invalid split-OFDM header")
    if header[4] != 1 or struct.unpack_from(">H", header, 6)[0] != HEADER_BYTES:
        raise ValueError("unsupported split-OFDM wire version")
    if zlib.crc32(header[:28]) & 0xFFFFFFFF != struct.unpack_from(">I", header, 28)[0]:
        raise ValueError("split-OFDM header CRC mismatch")
    payload_size = struct.unpack_from(">H", header, 22)[0]
    if payload_size > MAX_PAYLOAD:
        raise ValueError(f"implausible payload size {payload_size}")
    payload = stream.read(payload_size)
    if len(payload) != payload_size:
        raise ValueError("truncated split-OFDM payload")
    if zlib.crc32(payload) & 0xFFFFFFFF != struct.unpack_from(">I", header, 24)[0]:
        raise ValueError("split-OFDM payload CRC mismatch")
    return header, payload


def main() -> int:
    if len(sys.argv) != 3 or ":" not in sys.argv[2]:
        print(f"usage: {sys.argv[0]} CAPTURE S3_HOST:PORT", file=sys.stderr)
        return 2
    capture = Path(sys.argv[1])
    host, port_text = sys.argv[2].rsplit(":", 1)
    frames = 0
    first_sequence = None
    started = time.monotonic()
    deadline = started

    with capture.open("rb") as stream, socket.create_connection(
        (host, int(port_text)), timeout=10
    ) as connection:
        connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        while (frame := read_frame(stream)) is not None:
            header, payload = frame
            sequence = struct.unpack_from(">I", header, 8)[0]
            if first_sequence is None:
                first_sequence = sequence
            connection.sendall(header)
            connection.sendall(payload)
            frames += 1
            deadline += symbol_period(header[18])
            delay = deadline - time.monotonic()
            if delay > 0:
                time.sleep(delay)

    elapsed = time.monotonic() - started
    print(
        f"replayed {frames} frames in {elapsed:.3f} s "
        f"({frames / elapsed:.2f} symbols/s, first-sequence={first_sequence})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
