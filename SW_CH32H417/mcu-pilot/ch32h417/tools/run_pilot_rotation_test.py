#!/usr/bin/env python3
"""Build the real pilot-rotation cache test against an existing native receiver."""
import argparse
from pathlib import Path
import shlex
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--ffmpeg-build", type=Path, required=True)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--frequency", action="store_true", help="test frequency-Wiener factorization")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    port = root / "mcu-pilot/ch32h417"
    native = args.build_dir.resolve() / "native-profile"
    base = ["make", "-n", "-C", str(port), "AAC_BACKEND=ffmpeg", "MSC_ITERATIONS=0",
            f"BUILD_DIR={args.build_dir.resolve()}", f"FFMPEG_CH32_HOST_BUILD={args.ffmpeg_build.resolve()}"]
    def command(target, source):
        output = subprocess.check_output(base + ["-W", str(source), str(target)], text=True)
        commands = [shlex.split(line) for line in output.replace("\\\n", " ").splitlines()
                    if line.startswith(("c++ ", "g++ "))]
        return next(cmd for cmd in commands if cmd[-2:] == ["-o", str(target)])
    main_obj = native / "iq_wav_hash_test.o"
    link = command(native / "iq-wav-hash", main_obj)
    test_source = "wiener_factor_test.cpp" if args.frequency else "pilot_rotation_cache_test.cpp"
    substitutions = [(main_obj, port / f"tests/{test_source}", port / "tests/iq_wav_hash_test.cpp"),
                     (native / "dream/dream-2.3/src/chanest/ChanEstTime.cpp.o",
                      root / "dream-2.3/src/chanest/ChanEstTime.cpp", root / "dream-2.3/src/chanest/ChanEstTime.cpp")]
    if args.frequency:
        source = root / "dream-2.3/src/chanest/ChannelEstimation.cpp"
        substitutions.append((native / "dream/dream-2.3/src/chanest/ChannelEstimation.cpp.o", source, source))
    flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else []
    for original, source, recipe_source in substitutions:
        cmd = command(original, recipe_source)
        cmd[1:1] = flags
        cmd[cmd.index("-c") + 1] = str(source)
        obj = native / ("rotation-" + source.stem + ("-sanitize" if args.sanitize else "") + ".o")
        cmd[-1] = str(obj)
        subprocess.run(cmd, check=True, cwd=root)
        link[link.index(str(original))] = str(obj)
    link[1:1] = flags
    link[-1] = str(native / (("wiener-factor-test" if args.frequency else "pilot-rotation-test") +
                           ("-sanitize" if args.sanitize else "")))
    subprocess.run(link, check=True, cwd=root)
    subprocess.run([link[-1]], check=True, cwd=root)


if __name__ == "__main__":
    main()
