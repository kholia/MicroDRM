"""Exercise actual USB framing, bounded playback and partial player writes."""
import io
from pathlib import Path
import queue
import sys
import unittest
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from capture_audio import MAGIC, HEADER, StreamParser, WavCapture
from play_audio import PlayerOutput, player_command


class PartialPipe(io.BytesIO):
    def write(self, data):
        return super().write(data[:3])
    def close(self):
        self.closed_by_player = True


class FakeProcess:
    def __init__(self):
        self.stdin = PartialPipe()
    def wait(self, timeout=None):
        return 0


def packet(sequence, position, rate, flags, pcm=b""):
    return HEADER.pack(MAGIC, sequence, position, len(pcm) // 4,
                       rate, flags, zlib.crc32(pcm)) + pcm


class PlaybackTests(unittest.TestCase):
    def test_fragmented_usb_to_partial_player_pipe(self):
        process = FakeProcess()
        with patch("play_audio.subprocess.Popen", return_value=process) as spawn:
            player = PlayerOutput("aplay")
            capture = WavCapture(player)
            parser = StreamParser()
            pcm = b"\x01\x00\xff\xff" * 8
            wire = (packet(0, 0, 48000, 1) + packet(1, 0, 48000, 0, pcm) +
                    packet(2, 12, 48000, 0, pcm) + packet(3, 20, 48000, 2))
            for offset in range(0, len(wire), 7):
                for value in parser.feed(wire[offset:offset + 7]):
                    capture.accept(value)
            player.close()
            self.assertEqual(process.stdin.getvalue(), pcm + bytes(16) + pcm)
            self.assertTrue(capture.ended)
            self.assertEqual(capture.missing, 4)
            self.assertIn("48000", spawn.call_args.args[0])

    def test_bounded_queue_discards_old_audio(self):
        player = PlayerOutput("aplay")
        player.pending = queue.Queue(maxsize=1)
        player.writeframesraw(b"x" * 12288)
        self.assertEqual(player.pending.qsize(), 1)
        self.assertEqual(player.dropped_frames, 2048)

    def test_player_failure_is_reported(self):
        player = PlayerOutput("aplay")
        player.error = BrokenPipeError("test")
        with self.assertRaisesRegex(RuntimeError, "audio player failed"):
            player.writeframesraw(bytes(4))

    def test_ffplay_stereo_raw_format(self):
        command = player_command("ffplay", 32000)
        self.assertEqual(command[command.index("-f") + 1], "s16le")
        self.assertEqual(command[command.index("-ac") + 1], "2")
        self.assertEqual(command[command.index("-ar") + 1], "32000")
        with self.assertRaises(ValueError):
            player_command("ffplay", 32000, "default")


if __name__ == "__main__":
    unittest.main()
