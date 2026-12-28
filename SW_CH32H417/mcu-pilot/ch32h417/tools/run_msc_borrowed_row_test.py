#!/usr/bin/env python3
"""Exercise receiver/FEC borrowed-row lifetime with an existing native build."""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--receiver-source", type=Path,
                        help="compile an earlier receiver for a negative control")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    native = args.build_dir.resolve() / "native-profile"
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg",
            f"BUILD_DIR={args.build_dir.resolve()}"]

    def command_for(target, changed):
        output = subprocess.check_output(base + ["-W", str(changed), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith(("c++ ", "g++ "))]
        return next(command for command in commands if command[-2:] == ["-o", str(target)])

    original_main = native / "iq_wav_hash_test.o"
    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    suffix = "-reference" if args.receiver_source else ""
    link = command_for(native / "iq-wav-hash", original_main)
    for original, source in [
        (original_main, port / "tests/msc_borrowed_row_test.cpp"),
        (native / "dream/dream-2.3/src/DrmReceiver.cpp.o", root / "dream-2.3/src/DrmReceiver.cpp"),
        (native / "dream/dream-2.3/src/sourcedecoders/AudioSourceDecoder.cpp.o", root / "dream-2.3/src/sourcedecoders/AudioSourceDecoder.cpp"),
        (native / "dream/dream-2.3/src/MSC/xheaacsuperframe.cpp.o", root / "dream-2.3/src/MSC/xheaacsuperframe.cpp"),
    ]:
        command = command_for(original, source if original != original_main else port / "tests/iq_wav_hash_test.cpp")
        command[1:1] = flags
        actual = args.receiver_source.resolve() if args.receiver_source and source.name == "DrmReceiver.cpp" else source
        command[command.index("-c") + 1] = str(actual)
        if actual != source:
            command[1:1] = ["-I" + str(source.parent)]
        target = native / f"msc-row-{source.stem}{suffix}.o"
        command[-1] = str(target)
        subprocess.run(command, cwd=root, check=True)
        link[link.index(str(original))] = str(target)
    link[1:1] = flags
    binary = native / f"msc-borrowed-row-test{suffix}"
    link[-1] = str(binary)
    subprocess.run(link, cwd=root, check=True)
    subprocess.run([str(binary)], cwd=root, check=True)


if __name__ == "__main__":
    main()
