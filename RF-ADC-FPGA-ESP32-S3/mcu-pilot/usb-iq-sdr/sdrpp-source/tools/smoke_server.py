#!/usr/bin/env python3
"""Run SDR++ server briefly and require the Dream source to load."""

import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdrpp", type=pathlib.Path, required=True)
    parser.add_argument("--module", type=pathlib.Path, required=True)
    parser.add_argument(
        "--timeout", type=float, default=3.0,
        help="seconds to allow module initialization (default: 3)",
    )
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")

    executable = args.sdrpp.resolve()
    module = args.module.resolve()
    with tempfile.TemporaryDirectory(prefix="dream-sdrpp-smoke-") as root_text:
        root = pathlib.Path(root_text)
        config = {
            "modulesDirectory": str(root / "empty-modules"),
            "resourcesDirectory": "/usr/local/share/sdrpp",
            "modules": [str(module)],
            "moduleInstances": {
                "Dream Baby SDR Source": {
                    "enabled": True,
                    "module": "dream_baby_sdr_source",
                }
            },
            "source": "Dream Baby SDR",
            "frequency": 789000.0,
        }
        (root / "empty-modules").mkdir()
        (root / "config.json").write_text(json.dumps(config),
                                           encoding="utf-8")
        # Older Linux SDR++ builds can stall while ConfigManager logs and
        # creates a missing module config during dlopen().  Seed the same
        # defaults the module would create; this gate is about ABI loading
        # and instance initialization, not first-run config creation.
        module_config = {"device": "", "cdcPath": ""}
        (root / "dream_baby_sdr_source_config.json").write_text(
            json.dumps(module_config), encoding="utf-8"
        )
        output = ""
        timed_out = False
        returncode = None
        # Some CI/sandbox runs deny the server bind and libc can terminate
        # before buffered logs reach the pipe. Retry an empty early exit; the
        # purpose of this gate is module ABI/load/initialization, not TCP.
        for _ in range(3):
            command = [
                str(executable), "--server", "--addr", "127.0.0.1",
                "--port", "57352", "--root", str(root),
            ]
            # SDR++ server mode intentionally runs forever. On Linux its
            # stdout becomes block-buffered when captured, so SIGTERM could
            # discard the very initialization lines this gate is checking.
            stdbuf = shutil.which("stdbuf")
            if sys.platform.startswith("linux") and stdbuf:
                command = [stdbuf, "-oL", "-eL", *command]
            process = subprocess.Popen(
                command,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                env={**os.environ, "NSUnbufferedIO": "YES"},
            )
            try:
                output, _ = process.communicate(timeout=args.timeout)
            except subprocess.TimeoutExpired:
                timed_out = True
                process.terminate()
                try:
                    output, _ = process.communicate(timeout=2.0)
                except subprocess.TimeoutExpired:
                    process.kill()
                    output, _ = process.communicate()
            returncode = process.returncode
            if output:
                break

    loaded = (
        "Loading " + str(module) in output and
        "Initializing Dream Baby SDR Source (dream_baby_sdr_source)" in output and
        "Dream Baby SDR source selected at 789000" in output
    )
    load_error = ("Couldn't load " + str(module)) in output
    required = loaded and not load_error
    print(output, end="")
    print(f"dream-sdrpp-process returncode={returncode} timed-out={int(timed_out)}")
    print("dream-sdrpp-module-smoke verdict=" + ("PASS" if required else "FAIL"))
    return 0 if required else 1


if __name__ == "__main__":
    raise SystemExit(main())
