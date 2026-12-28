#!/usr/bin/env python3
"""Link the AU scheduler test with an existing native FFmpeg receiver build."""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--wide", action="store_true", help="test the 18 kHz receiver profile")
    parser.add_argument("--sanitize", action="store_true",
                        help="instrument the scheduler and test with ASan/UBSan")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    build = args.build_dir.resolve()
    native = build / "native-profile"
    source_object = native / "iq_wav_hash_test.o"
    source_binary = native / "iq-wav-hash"
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg", f"BUILD_DIR={build}", "WIDE_DRM=" + ("1" if args.wide else "0"), "MSC_ITERATIONS=0"]
    def command_for(target, changed):
        output = subprocess.check_output(base + ["-W", str(changed), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith("c++ ") or line.startswith("g++ ")]
        return next(command for command in commands if command[-2:] == ["-o", str(target)])
    compile_command = command_for(source_object, port / "tests/iq_wav_hash_test.cpp")
    compile_command[compile_command.index("-c") + 1] = str(port / "tests/audio_slice_test.cpp")
    suffix = "-sanitize" if args.sanitize else ""
    test_object = native / f"audio_slice_test{suffix}.o"
    compile_command[-1] = str(test_object)
    sanitizer_flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    compile_command[1:1] = sanitizer_flags
    subprocess.run(compile_command, cwd=root, check=True)
    link_command = command_for(source_binary, source_object)
    link_command = [str(test_object) if item == str(source_object) else item for item in link_command]
    original = native / "dream/dream-2.3/src/sourcedecoders/AudioSourceDecoder.cpp.o"
    instrumented = native / f"audio-slice-decoder{suffix}.o"
    source = root / "dream-2.3/src/sourcedecoders/AudioSourceDecoder.cpp"
    decoder_command = command_for(original, source)
    decoder_command[1:1] = sanitizer_flags
    decoder_command[-1] = str(instrumented)
    subprocess.run(decoder_command, cwd=root, check=True)
    link_command = [str(instrumented) if item == str(original) else item for item in link_command]
    frame_source = root / "dream-2.3/src/MSC/xheaacsuperframe.cpp"
    frame_original = native / "dream/dream-2.3/src/MSC/xheaacsuperframe.cpp.o"
    frame_object = native / f"audio-slice-superframe{suffix}.o"
    frame_command = command_for(frame_original, frame_source)
    frame_command[1:1] = sanitizer_flags
    frame_command[-1] = str(frame_object)
    subprocess.run(frame_command, cwd=root, check=True)
    link_command = [str(frame_object) if item == str(frame_original) else item for item in link_command]
    if args.sanitize:
        link_command[1:1] = sanitizer_flags
    test_binary = native / f"audio-slice-test{suffix}"
    link_command[-1] = str(test_binary)
    subprocess.run(link_command, cwd=root, check=True)
    subprocess.run([str(test_binary)], cwd=root, check=True)


if __name__ == "__main__":
    main()
