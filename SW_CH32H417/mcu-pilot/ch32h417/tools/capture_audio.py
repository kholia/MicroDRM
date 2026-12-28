#!/usr/bin/env python3
"""Toggle live CH32 USB PCM capture and save a stereo S16 WAV at its source rate."""
import argparse
import contextlib
import struct
import time
import wave
import zlib

MAGIC = b"CH32AU01"
HEADER = struct.Struct("<8s6I")


class StreamParser:
    """Separate whole console lines from framed audio across USB reads."""
    def __init__(self, console=lambda data: None):
        self.pending = bytearray()
        self.console = console

    def feed(self, data):
        self.pending.extend(data)
        packets = []
        while self.pending:
            if self.pending.startswith(MAGIC):
                if len(self.pending) < HEADER.size:
                    break
                _, sequence, position, frames, rate, flags, crc = HEADER.unpack_from(self.pending)
                limit = {0: 128, 1: 0, 2: 0, 4: 32768, 8: 256}.get(flags)
                if rate not in (32000, 48000) or limit is None or frames > limit:
                    raise ValueError("invalid USB audio header")
                if limit and frames == 0:
                    raise ValueError("invalid USB audio frame length")
                bytes_per_frame = 0 if flags == 4 else 2 if flags == 8 else 4
                length = HEADER.size + frames * bytes_per_frame
                if len(self.pending) < length:
                    break
                payload = bytes(self.pending[HEADER.size:length])
                del self.pending[:length]
                if zlib.crc32(payload) != crc:
                    raise ValueError(f"USB audio CRC mismatch at sequence {sequence}")
                if flags == 4:
                    payload = bytes(frames * 4)
                elif flags == 8:
                    stereo = bytearray(frames * 4)
                    low, high = payload[::2], payload[1::2]
                    stereo[0::4] = stereo[2::4] = low
                    stereo[1::4] = stereo[3::4] = high
                    payload = bytes(stereo)
                packets.append((sequence, position, rate, flags, payload))
            else:
                magic = self.pending.find(MAGIC)
                newline = self.pending.find(b"\n")
                if newline >= 0 and (magic < 0 or newline < magic):
                    self.console(bytes(self.pending[:newline + 1]))
                    del self.pending[:newline + 1]
                elif magic > 0:
                    self.console(bytes(self.pending[:magic]))
                    del self.pending[:magic]
                else:
                    if len(self.pending) > 4096:
                        raise ValueError("unrecognized USB stream; is live audio firmware flashed?")
                    break
        return packets


class WavCapture:
    def __init__(self, output, frame_limit=0, seconds=None):
        self.output = output
        self.limit = frame_limit
        self.seconds = seconds
        self.rate = 32000
        self.sequence = None
        self.position = 0
        self.frames = 0
        self.missing = 0
        self.peak = 0
        self.nonzero = 0
        self.ended = False

    def write(self, payload, missing=False):
        frames = len(payload) // 4
        if self.limit:
            frames = min(frames, max(0, self.limit - self.frames))
        payload = payload[:frames * 4]
        self.output.writeframesraw(payload)
        self.frames += frames
        if missing:
            self.missing += frames
        else:
            for (sample,) in struct.iter_unpack("<h", payload):
                self.peak = max(self.peak, abs(sample))
                self.nonzero += sample != 0

    def accept(self, packet):
        sequence, position, rate, flags, payload = packet
        if flags == 1:
            if self.sequence is not None or sequence != 0 or position != 0:
                raise ValueError("unexpected audio session restart")
            self.sequence = 1
            self.rate = rate
            self.output.setframerate(rate)
            if self.seconds is not None:
                self.limit = int(self.seconds * rate)
            return
        if self.sequence is None:
            return  # Discard a previous session while waiting for our START.
        if sequence != self.sequence:
            raise ValueError(f"USB audio sequence {sequence}, expected {self.sequence}")
        self.sequence = (sequence + 1) & 0xffffffff
        if rate != self.rate:
            raise ValueError("audio sample rate changed during capture")
        gap = (position - self.position) & 0xffffffff
        # Firmware bursts are small. Bound corrupt or ambiguous positions so
        # a bad stream cannot silently allocate hours of zeros on the host.
        if gap > self.rate * 60:
            raise ValueError(f"invalid audio frame position {position}")
        while gap:
            count = min(gap, 4096)
            self.write(bytes(count * 4), missing=True)
            gap -= count
        self.write(payload)
        self.position = (position + len(payload) // 4) & 0xffffffff
        self.ended = flags == 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/serial/by-id/usb-wch.cn_CH32H417-if00")
    parser.add_argument("--output", required=True)
    parser.add_argument("--seconds", type=float, default=30,
                        help="WAV duration; 0 records until Ctrl-C")
    parser.add_argument("--timeout", type=float, default=180,
                        help="maximum wall time including acquisition")
    parser.add_argument("--log", help="save concurrent DRM/EVENT console lines")
    args = parser.parse_args()
    if args.seconds < 0 or args.timeout <= 0:
        parser.error("seconds must be nonnegative and timeout positive")
    import serial
    with contextlib.ExitStack() as stack:
        log = stack.enter_context(open(args.log, "wb", buffering=0)) if args.log else None

        def console(data):
            if log:
                log.write(data)

        port = stack.enter_context(serial.Serial(args.port, 115200,
                                                 timeout=.1, exclusive=True))
        # Stop/drain any abandoned capture before requesting a fresh session.
        port.write(b"~A")
        until = time.monotonic() + .5
        while time.monotonic() < until:
            port.read(port.in_waiting or 1)
        output = stack.enter_context(wave.open(args.output, "wb"))
        output.setparams((2, 2, 32000, 0, "NONE", "not compressed"))
        capture = WavCapture(output, seconds=args.seconds)
        stream = StreamParser(console)
        deadline = time.monotonic() + args.timeout
        stopping = False
        stop_deadline = deadline
        last_progress = time.monotonic()
        port.write(b"~m~a")
        print("USB capture enabled; waiting for PCM (Ctrl-C stops cleanly).", flush=True)
        try:
            while not capture.ended:
                try:
                    for packet in stream.feed(port.read(port.in_waiting or 1)):
                        capture.accept(packet)
                        if packet[3] == 1:
                            print(f"Capture acknowledged: {capture.rate} Hz, stereo S16.", flush=True)
                except KeyboardInterrupt:
                    stopping = True
                    port.write(b"~A")
                    stop_deadline = time.monotonic() + 3
                now = time.monotonic()
                if now - last_progress >= 5:
                    print(f"Captured {capture.frames / capture.rate:.2f}s; "
                          f"USB gap frames={capture.missing}, peak={capture.peak}",
                          flush=True)
                    last_progress = now
                if not stopping and (now >= deadline or
                    (capture.limit and capture.frames >= capture.limit)):
                    port.write(b"~A")
                    stopping = True
                    stop_deadline = now + 3
                if stopping and now >= stop_deadline:
                    raise RuntimeError("no USB audio END received; WAV contains the completed prefix")
        finally:
            port.write(b"~A")
        print(f"Saved {capture.frames / capture.rate:.3f}s to {args.output}; "
              f"USB gap frames={capture.missing}, peak={capture.peak}, "
              f"nonzero samples={capture.nonzero}.")
        if not capture.frames:
            raise SystemExit("No PCM arrived before the timeout; decoding may still be acquiring.")


if __name__ == "__main__":
    main()
