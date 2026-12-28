#!/usr/bin/env python3
"""Hold FAC/SDC consumers while checking bounded FIFOs and exact MSC output."""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--demapper-source", type=Path,
                        help="compile an earlier demapper for a regression comparison")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    build = args.build_dir.resolve()
    native = build / "native-profile"
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg", f"BUILD_DIR={build}"]

    def command_for(target, changed):
        output = subprocess.check_output(base + ["-W", str(changed), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith("c++ ") or line.startswith("g++ ")]
        return next(command for command in commands if command[-2:] == ["-o", str(target)])

    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    original_main = native / "iq_wav_hash_test.o"
    link = command_for(native / "iq-wav-hash", original_main)
    link.remove(str(original_main))
    sources = [port / "tests/streaming_demap_test.cpp",
               root / "dream-2.3/src/ofdmcellmapping/OFDMCellMapping.cpp",
               root / "dream-2.3/src/interleaver/SymbolInterleaver.cpp"]
    for source in sources:
        original = (native / "streaming_demap_test.o" if source == sources[0]
                    else native / "dream" / (str(source.relative_to(root)) + ".o"))
        command = command_for(original, source)
        command[1:1] = flags + ["-DDREAM_CONTROL_FIFO_TEST_MAIN=1"]
        suffix = "-reference" if args.demapper_source else ""
        target = native / f"control-fifo-{source.stem}{suffix}.o"
        if args.demapper_source and source.stem == "OFDMCellMapping":
            command[command.index("-c") + 1] = str(args.demapper_source.resolve())
            command[1:1] = ["-I" + str(source.parent)]
        command[-1] = str(target)
        subprocess.run(command, cwd=root, check=True)
        link[link.index(str(original))] = str(target)
    link[1:1] = flags
    binary = native / ("control-fifo-test-reference" if args.demapper_source else "control-fifo-test")
    link[-1] = str(binary)
    subprocess.run(link, cwd=root, check=True)
    subprocess.run([str(binary)], cwd=root, check=True)


if __name__ == "__main__":
    main()
