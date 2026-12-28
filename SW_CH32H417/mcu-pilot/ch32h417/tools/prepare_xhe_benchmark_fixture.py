#!/usr/bin/env python3
"""Extract MP4 xHE-AAC configuration and access units for the host benchmark."""

import argparse
import json
import pathlib
import re
import subprocess
import tempfile


def capture_json(command):
    return json.loads(subprocess.check_output(command, text=True))


def decode_ffprobe_hex(dump):
    output = bytearray()
    for line in dump.splitlines():
        if ":" not in line:
            continue
        hexadecimal = line.split(":", 1)[1].split("  ", 1)[0]
        output.extend(bytes.fromhex("".join(re.findall(r"[0-9a-fA-F]{2}",
                                                        hexadecimal))))
    return bytes(output)


def main():
    parser = argparse.ArgumentParser(
        description="make a .raw/.sizes fixture for xhe_decoder_benchmark")
    parser.add_argument("input", type=pathlib.Path)
    parser.add_argument("output_prefix", type=pathlib.Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--ffprobe", default="ffprobe")
    args = parser.parse_args()

    stream_data = capture_json([
        args.ffprobe, "-v", "error", "-select_streams", "a:0",
        "-show_entries", "stream=codec_name,profile,extradata",
        "-show_data", "-of", "json", str(args.input),
    ])
    streams = stream_data.get("streams", [])
    if len(streams) != 1:
        raise SystemExit("input must contain an audio stream")
    stream = streams[0]
    if stream.get("profile") != "xHE-AAC":
        raise SystemExit("selected audio stream is not xHE-AAC")
    config = decode_ffprobe_hex(stream.get("extradata", ""))
    if not config:
        raise SystemExit("xHE-AAC AudioSpecificConfig is missing")

    packet_data = capture_json([
        args.ffprobe, "-v", "error", "-select_streams", "a:0",
        "-show_entries", "packet=size", "-of", "json", str(args.input),
    ])
    sizes = [int(packet["size"]) for packet in packet_data.get("packets", [])]
    if not sizes or any(size <= 0 or size > 65536 for size in sizes):
        raise SystemExit("invalid or empty access-unit list")

    args.output_prefix.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temporary:
        payload_path = pathlib.Path(temporary) / "payload.usac"
        subprocess.run([
            args.ffmpeg, "-v", "error", "-y", "-i", str(args.input),
            "-map", "0:a:0", "-c", "copy", "-f", "data",
            str(payload_path),
        ], check=True)
        payload = payload_path.read_bytes()
    if sum(sizes) != len(payload):
        raise SystemExit("packet sizes do not match extracted payload")

    raw_path = args.output_prefix.with_suffix(".raw")
    sizes_path = args.output_prefix.with_suffix(".sizes")
    libxaac_meta_path = args.output_prefix.with_suffix(".libxaac.meta")
    raw_path.write_bytes(config + payload)
    sizes_path.write_text("".join(f"{size}\n" for size in sizes))
    libxaac_meta_path.write_text(
        f"-dec_info_init:{len(config)}\n"
        "-g_track_count:1\n"
        "-movie_time_scale:48000\n"
        "-media_time_scale:48000\n"
        f"-ia_mp4_stsz_entries:{len(sizes)}\n"
        "-playTimeInSamples:0\n"
        "-startOffsetInSamples:0\n"
        "-useEditlist:0\n"
        + "".join(f"-ia_mp4_stsz_size:{size}\n" for size in sizes)
    )
    print(f"raw={raw_path} sizes={sizes_path} config_bytes={len(config)} "
          f"libxaac_meta={libxaac_meta_path} access_units={len(sizes)} "
          f"payload_bytes={len(payload)}")


if __name__ == "__main__":
    main()
