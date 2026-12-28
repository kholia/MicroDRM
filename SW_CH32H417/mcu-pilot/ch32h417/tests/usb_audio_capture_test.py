#!/usr/bin/env python3
"""Cross-language transport, WAV, gap timing and corruption checks."""
import importlib.util
import io
from pathlib import Path
import struct
import subprocess
import sys
import unittest
import wave

fixture_binary = sys.argv.pop(1)
fixture = subprocess.check_output([fixture_binary])
spec = importlib.util.spec_from_file_location(
    "capture_audio", Path(__file__).parents[1] / "tools/capture_audio.py")
audio = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audio)


class CaptureTest(unittest.TestCase):
    def packets(self, size):
        console = []
        parser = audio.StreamParser(console.append)
        packets = []
        for start in range(0, len(fixture), size):
            packets.extend(parser.feed(fixture[start:start + size]))
        self.assertEqual(b"".join(console), b"EVENT usb_ready\nDRM fault=0x00000000\n")
        self.assertEqual(parser.pending, b"")
        return packets

    def test_fragmented_transport_writes_exact_wav_and_gap_timing(self):
        samples = struct.pack("<6h", 32767, -32768, 0, 42, -1, 1234)
        expected = samples + bytes(8) + samples + bytes(8 + 5 * 4)
        for size in (1, 7, 32, 64, 4096):
            with self.subTest(chunk=size):
                memory = io.BytesIO()
                with wave.open(memory, "wb") as output:
                    output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
                    capture = audio.WavCapture(output, 0)
                    for packet in self.packets(size):
                        capture.accept(packet)
                with wave.open(io.BytesIO(memory.getvalue()), "rb") as source:
                    self.assertEqual(source.getparams()[:4], (2, 2, 32000, 15))
                    self.assertEqual(source.readframes(100), expected)
                self.assertTrue(capture.ended)
                self.assertEqual(capture.missing, 4)
                self.assertEqual(capture.peak, 32768)

    def test_compact_mono_max_packet_expands_losslessly(self):
        compact = subprocess.check_output([fixture_binary, "48k", "compact"])
        parser = audio.StreamParser()
        packets = []
        for start in range(0, len(compact), 37):
            packets.extend(parser.feed(compact[start:start + 37]))
        self.assertEqual(len(packets), 3)
        self.assertEqual(packets[1][:4], (1, 0, 48000, 8))
        self.assertEqual(
            list(struct.iter_unpack("<hh", packets[1][4])),
            [(-32768 + i * 257,) * 2 for i in range(256)])
        self.assertEqual(packets[2][:4], (2, 256, 48000, 2))
        self.assertEqual(len(compact), 3 * audio.HEADER.size + 512)
        broken = bytearray(compact)
        broken[2 * audio.HEADER.size + 511] ^= 1
        with self.assertRaisesRegex(ValueError, "CRC mismatch"):
            audio.StreamParser().feed(broken)

    def test_rejects_corrupt_payload(self):
        broken = bytearray(fixture)
        first_data = broken.find(audio.MAGIC, broken.find(audio.MAGIC) + 1)
        broken[first_data + 32] ^= 1
        with self.assertRaisesRegex(ValueError, "CRC mismatch"):
            audio.StreamParser().feed(broken)

    def test_rejects_sequence_loss(self):
        memory = io.BytesIO()
        with wave.open(memory, "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            capture = audio.WavCapture(output, 0)
            packets = self.packets(7)
            capture.accept(packets[0])
            with self.assertRaisesRegex(ValueError, "sequence"):
                capture.accept(packets[2])

    def test_duration_limit(self):
        memory = io.BytesIO()
        with wave.open(memory, "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            capture = audio.WavCapture(output, 6)
            for packet in self.packets(64):
                capture.accept(packet)
        with wave.open(io.BytesIO(memory.getvalue()), "rb") as source:
            self.assertEqual(source.getnframes(), 6)
        self.assertEqual(capture.missing, 2)

    def test_48000_source_rate_and_seconds_limit(self):
        packets = audio.StreamParser().feed(subprocess.check_output([fixture_binary, "48k"]))
        memory = io.BytesIO()
        with wave.open(memory, "wb") as output:
            output.setparams((2, 2, 32000, 0, "NONE", "not compressed"))
            capture = audio.WavCapture(output, seconds=6 / 48000)
            for packet in packets:
                capture.accept(packet)
        with wave.open(io.BytesIO(memory.getvalue()), "rb") as source:
            self.assertEqual(source.getframerate(), 48000)
            self.assertEqual(source.getnframes(), 6)


unittest.main()
