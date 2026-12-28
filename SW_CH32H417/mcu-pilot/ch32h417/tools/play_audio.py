#!/usr/bin/env python3
"""Play the CH32 USB PCM stream directly through aplay or ffplay (no WAV file)."""
import argparse
import contextlib
import math
import queue
import shutil
import subprocess
import sys
import threading
import time

from capture_audio import StreamParser, WavCapture


def player_command(player, rate, device=None):
    if player == "aplay":
        command = ["aplay", "-q", "-t", "raw", "-f", "S16_LE", "-c", "2",
                   "-r", str(rate), "--buffer-time=200000"]
        return command + (["-D", device] if device else [])
    if device:
        raise ValueError("--device requires --player aplay")
    return ["ffplay", "-nodisp", "-autoexit", "-loglevel", "warning",
            "-f", "s16le", "-ar", str(rate), "-ac", "2", "-i", "pipe:0"]


class PlayerOutput:
    """Keep USB reading independent of the sound device's blocking writes.

    Limit queued PCM to about two seconds. If playback falls behind, discard
    old queued audio and report it instead of growing latency indefinitely.
    """
    def __init__(self, player, device=None):
        self.player, self.device = player, device
        self.process = self.worker = self.pending = None
        self.error = None
        self.dropped_frames = 0

    def setframerate(self, rate):
        if self.process is not None:
            raise ValueError("unexpected player restart")
        self.pending = queue.Queue(maxsize=max(1, math.ceil(rate * 4 * 2 / 4096)))
        self.process = subprocess.Popen(player_command(self.player, rate, self.device),
                                        stdin=subprocess.PIPE, bufsize=0)
        self.worker = threading.Thread(target=self._play, daemon=True)
        self.worker.start()

    def _play(self):
        try:
            while True:
                block = self.pending.get()
                if block is None:
                    break
                view = memoryview(block)
                while view:
                    count = self.process.stdin.write(view)
                    if not count:
                        raise BrokenPipeError("audio player closed its input")
                    view = view[count:]
        except (OSError, ValueError) as error:
            self.error = error
        finally:
            with contextlib.suppress(OSError):
                self.process.stdin.close()

    def writeframesraw(self, payload):
        if self.error:
            raise RuntimeError(f"audio player failed: {self.error}")
        for offset in range(0, len(payload), 4096):
            block = payload[offset:offset + 4096]
            while True:
                try:
                    self.pending.put_nowait(block)
                    break
                except queue.Full:
                    # Only this thread adds data, but the player can consume
                    # it between Full and get_nowait.
                    try:
                        self.dropped_frames += len(self.pending.get_nowait()) // 4
                    except queue.Empty:
                        pass

    def close(self):
        if self.process is None:
            return
        if self.worker.is_alive():
            # There is always one free slot after dropping a block, without
            # waiting on a stopped or failed sound device.
            while True:
                try:
                    self.pending.put_nowait(None)
                    break
                except queue.Full:
                    with contextlib.suppress(queue.Empty):
                        self.pending.get_nowait()
            self.worker.join(timeout=3)
        try:
            self.process.wait(timeout=1)
        except subprocess.TimeoutExpired:
            self.process.terminate()
            try:
                self.process.wait(timeout=1)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/serial/by-id/usb-wch.cn_CH32H417-if00")
    parser.add_argument("--player", choices=("auto", "aplay", "ffplay"), default="auto")
    parser.add_argument("--device", help="ALSA output name, e.g. default or pulse (aplay only)")
    parser.add_argument("--seconds", type=float, default=0, help="PCM duration; 0 plays until Ctrl-C")
    parser.add_argument("--timeout", type=float, default=0, help="wall-time limit; 0 waits indefinitely")
    parser.add_argument("--log", help="save concurrent DRM/EVENT console lines")
    parser.add_argument("--verbose", action="store_true", help="print concurrent console lines")
    args = parser.parse_args()
    if args.seconds < 0 or args.timeout < 0:
        parser.error("seconds and timeout must be nonnegative")
    player = args.player
    if player == "auto":
        player = next((name for name in ("aplay", "ffplay") if shutil.which(name)), None)
    if not player or not shutil.which(player):
        parser.error("install aplay (alsa-utils) or ffplay, or select an installed --player")
    if args.device and player != "aplay":
        parser.error("--device requires --player aplay")
    import serial
    with contextlib.ExitStack() as stack:
        log = stack.enter_context(open(args.log, "wb", buffering=0)) if args.log else None
        def console(data):
            if log:
                log.write(data)
            if args.verbose:
                print(data.decode("utf-8", errors="replace"), end="", flush=True)
        port = stack.enter_context(serial.Serial(args.port, 115200, timeout=.1, exclusive=True))
        output = PlayerOutput(player, args.device)
        stack.callback(output.close)
        port.write(b"~A")
        drain_until = time.monotonic() + .5
        while time.monotonic() < drain_until:
            port.read(port.in_waiting or 1)
        capture = WavCapture(output, seconds=args.seconds)
        stream = StreamParser(console)
        deadline = time.monotonic() + args.timeout if args.timeout else float("inf")
        stopping = False
        stop_deadline = float("inf")
        progress = time.monotonic()
        port.write(b"~m~a")
        print(f"USB audio enabled → {player}; waiting for PCM. Ctrl-C stops.", flush=True)
        try:
            while not capture.ended:
                try:
                    for packet in stream.feed(port.read(port.in_waiting or 1)):
                        capture.accept(packet)
                        if packet[3] == 1:
                            print(f"Playing stereo S16 at {capture.rate} Hz.", flush=True)
                except KeyboardInterrupt:
                    stopping = True
                    port.write(b"~A")
                    stop_deadline = time.monotonic() + 3
                if output.error:
                    raise RuntimeError(f"audio player failed: {output.error}")
                if output.process and output.process.poll() is not None:
                    raise RuntimeError(f"audio player exited with status {output.process.returncode}")
                now = time.monotonic()
                if now - progress >= 5:
                    print(f"PCM {capture.frames / capture.rate:.1f}s; peak={capture.peak}; "
                          f"USB gap frames={capture.missing}; "
                          f"playback dropped frames={output.dropped_frames}", flush=True)
                    progress = now
                if not stopping and (now >= deadline or
                        (capture.limit and capture.frames >= capture.limit)):
                    port.write(b"~A")
                    stopping = True
                    stop_deadline = now + 3
                if stopping and now >= stop_deadline:
                    raise RuntimeError("no USB audio END received")
        finally:
            port.write(b"~A")
        print(f"Stopped: {capture.frames / capture.rate:.2f}s PCM; "
              f"peak={capture.peak}; nonzero samples={capture.nonzero}; "
              f"USB gap frames={capture.missing}; playback dropped frames={output.dropped_frames}.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))
