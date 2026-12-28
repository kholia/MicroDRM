#!/usr/bin/env python3
"""Replay recorded AUs through the MCU adapter and its static allocation hooks.

Uses an existing native receiver build for its normal compile/link flags.
Pass a sanitized FFmpeg build to instrument the codec library as well.
"""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--ffmpeg-build-dir", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--rf-spill", action="store_true",
                        help="reserve the spare plane exclusively for the split RF queue")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    build = args.build_dir.resolve()
    native = build / "native-profile"
    ffmpeg = args.ffmpeg_build_dir.resolve()
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg", f"BUILD_DIR={build}"]

    def command_for(target, changed):
        output = subprocess.check_output(base + ["-W", str(changed), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith("c++ ") or line.startswith("g++ ")]
        return next(command for command in commands if command[-2:] == ["-o", str(target)])

    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    if args.rf_spill:
        flags += ["-DDREAM_FFMPEG_TEST_RF_SPILL=1"]
    objects = []
    original = native / "iq_wav_hash_test.o"
    compile_base = command_for(original, port / "tests/iq_wav_hash_test.cpp")
    for name in ("ffmpeg_adapter_test", "ffmpeg_static_plan_host"):
        command = list(compile_base)
        command[1:1] = flags
        command[command.index("-c") + 1] = str(port / f"tests/{name}.cpp")
        target = native / f"{name}-static.o"
        command[-1] = str(target)
        subprocess.run(command, cwd=root, check=True)
        objects.append(str(target))
    adapter = root / "dream-2.3/src/sourcedecoders/ffmpeg_aac_codec.cpp"
    original_adapter = native / "dream/dream-2.3/src/sourcedecoders/ffmpeg_aac_codec.cpp.o"
    command = command_for(original_adapter, adapter)
    command[1:1] = flags + ["-DDREAM_FFMPEG_TEST_STATIC_PLANS=1"]
    static_adapter = native / "ffmpeg-adapter-static.o"
    command[-1] = str(static_adapter)
    subprocess.run(command, cwd=root, check=True)
    link = command_for(native / "iq-wav-hash", original)
    link = [str(static_adapter) if item == str(original_adapter) else item for item in link]
    link[link.index(str(original)):link.index(str(original)) + 1] = objects
    for index, item in enumerate(link):
        if item.endswith(("/libavcodec/libavcodec.a", "/libavutil/libavutil.a")):
            link[index] = str(ffmpeg / Path(item).parent.name / Path(item).name)
    link[1:1] = flags + ["-Wl,--wrap=malloc,--wrap=realloc,--wrap=free,--wrap=posix_memalign"]
    binary = native / "ffmpeg-adapter-static-test"
    link[-1] = str(binary)
    subprocess.run(link, cwd=root, check=True)
    subprocess.run([str(binary), str(root / "mcu-pilot/assets/pune_xhe_32k.raw"),
                    str(root / "mcu-pilot/assets/pune_xhe_32k.sizes")], cwd=root, check=True)


if __name__ == "__main__":
    main()
