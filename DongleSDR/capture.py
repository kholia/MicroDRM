#!/usr/bin/env python3
"""Capture DongleSDR frames as raw interleaved little-endian signed 16-bit I/Q."""

import argparse
import struct
import sys
import zlib

SYNC = b"DSDR\x89IQ\x01"
IQ_BYTES = 64 * 4
BODY_BYTES = 4 + IQ_BYTES
FRAME_BYTES = len(SYNC) + BODY_BYTES + 4


class Decoder:
    def __init__(self):
        self.buffer = bytearray()
        self.previous_sequence = None
        self.bad_crc = 0
        self.missing = 0
        self.discontinuities = 0

    def feed(self, chunk):
        self.buffer.extend(chunk)
        while True:
            start = self.buffer.find(SYNC)
            if start < 0:
                del self.buffer[:-(len(SYNC) - 1)]
                return
            del self.buffer[:start]
            if len(self.buffer) < FRAME_BYTES:
                return

            body = self.buffer[len(SYNC):len(SYNC) + BODY_BYTES]
            expected_crc, = struct.unpack_from("<I", self.buffer, FRAME_BYTES - 4)
            if zlib.crc32(body) != expected_crc:
                self.bad_crc += 1
                del self.buffer[0]
                continue

            sequence, = struct.unpack_from("<I", body)
            if self.previous_sequence is not None:
                delta = (sequence - self.previous_sequence) & 0xffffffff
                if 0 < delta < 0x80000000:
                    self.missing += delta - 1
                else:
                    self.discontinuities += 1
            self.previous_sequence = sequence
            del self.buffer[:FRAME_BYTES]
            yield body[4:]


def self_test():
    def frame(sequence, iq):
        body = struct.pack("<I", sequence) + iq
        return SYNC + body + struct.pack("<I", zlib.crc32(body))

    payload = bytes(range(256))
    damaged = bytearray(frame(0, payload))
    del damaged[20]
    stream = (b"junk" + frame(0xfffffffe, payload) + frame(0xffffffff, payload)
              + damaged + frame(1, payload) + frame(0, payload))
    decoder = Decoder()
    output = [iq for offset in range(0, len(stream), 11)
              for iq in decoder.feed(stream[offset:offset + 11])]
    assert output == [payload] * 4
    assert (decoder.bad_crc, decoder.missing, decoder.discontinuities) == (1, 1, 1)
    print("Frame parser passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--port", help="USB serial device")
    source.add_argument("--input", help="decode a file of framed bytes")
    source.add_argument("--self-test", action="store_true")
    parser.add_argument("-o", "--output", default="-", help="raw IQ output (default stdout)")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return

    if args.port:
        try:
            import serial
        except ImportError:
            parser.error("live capture requires pyserial")
        stream = serial.Serial(args.port, 2_000_000, timeout=0.1)
    else:
        stream = open(args.input, "rb")

    decoder = Decoder()
    frames = 0
    with stream:
        output = sys.stdout.buffer if args.output == "-" else open(args.output, "wb")
        try:
            while True:
                chunk = stream.read(4096)
                if not chunk and args.input:
                    break
                for iq in decoder.feed(chunk):
                    output.write(iq)
                    frames += 1
        except KeyboardInterrupt:
            pass
        finally:
            if args.output == "-":
                output.flush()
            else:
                output.close()
            print(f"{frames} frames, {decoder.missing} missing, "
                  f"{decoder.bad_crc} CRC errors, "
                  f"{decoder.discontinuities} sequence resets or duplicates",
                  file=sys.stderr)


if __name__ == "__main__":
    main()
