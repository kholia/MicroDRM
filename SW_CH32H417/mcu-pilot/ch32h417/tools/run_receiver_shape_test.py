#!/usr/bin/env python3
"""Measure actual receiver allocations across narrow and wide DRM geometries."""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    native = args.build_dir.resolve() / "native-profile"
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg", f"BUILD_DIR={args.build_dir.resolve()}"]

    def command_for(target, source):
        output = subprocess.check_output(base + ["-W", str(source), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith(("c++ ", "g++ "))]
        return next(command for command in commands if command[-2:] == ["-o", str(target)])

    main_object = native / "iq_wav_hash_test.o"
    link = command_for(native / "iq-wav-hash", main_object)
    sources = ["DrmReceiver.cpp", "ofdmcellmapping/CellMappingTable.cpp",
               "sourcedecoders/AudioSourceDecoder.cpp", "MSC/xheaacsuperframe.cpp",
               "mlc/MLC.cpp", "mlc/ViterbiDecoder.cpp", "mlc/BitInterleaver.cpp",
               "interleaver/BlockInterleaver.cpp"]
    replacements = [(main_object, port / "tests/receiver_shape_test.cpp",
                     port / "tests/iq_wav_hash_test.cpp")]
    replacements += [(native / f"dream/dream-2.3/src/{name}.o",
                      root / f"dream-2.3/src/{name}", root / f"dream-2.3/src/{name}")
                     for name in sources]
    for original, source, recipe_source in replacements:
        command = command_for(original, recipe_source)
        # Host-only sizing experiment: avoid the narrow image's 4608-row
        # trap while measuring the independently accounted dynamic heap.
        command[1:1] = ["-DDREAM_CH32_VITERBI_DECISION_ROWS=16384"]
        command[command.index("-c") + 1] = str(source)
        obj = native / f"shape-{source.stem}.o"
        command[-1] = str(obj)
        subprocess.run(command, check=True, cwd=root)
        link[link.index(str(original))] = str(obj)
    binary = native / "receiver-shape-test"
    link[-1] = str(binary)
    subprocess.run(link, check=True, cwd=root)
    for occupancy in (2, 4, 5):
        print(f"Spectrum occupancy {occupancy}:", flush=True)
        subprocess.run([str(binary), str(occupancy)], check=True, cwd=root, timeout=30)


if __name__ == "__main__":
    main()
