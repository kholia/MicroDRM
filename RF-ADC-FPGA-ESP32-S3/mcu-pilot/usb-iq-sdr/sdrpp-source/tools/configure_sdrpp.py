#!/usr/bin/env python3
"""Register the Dream Baby SDR module without replacing SDR++ configuration."""

import argparse
import datetime
import json
import pathlib
import shutil
import sys
import tempfile


MODULE_NAME = "dream_baby_sdr_source"
INSTANCE_NAME = "Dream Baby SDR Source"
SOURCE_NAME = "Dream Baby SDR"


def arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", type=pathlib.Path, required=True)
    parser.add_argument("--module", type=pathlib.Path, required=True)
    parser.add_argument("--select", action="store_true",
                        help="select the source, 789-kHz center, and normal tuning")
    parser.add_argument("--remove", action="store_true")
    return parser.parse_args()


def atomic_write(path: pathlib.Path, contents: str) -> None:
    with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False) as out:
        temporary = pathlib.Path(out.name)
        out.write(contents)
        out.flush()
    temporary.replace(path)


def main() -> int:
    args = arguments()
    config_path = args.config.expanduser().resolve()
    module_path = args.module.expanduser().resolve()
    if not config_path.is_file():
        print(f"SDR++ config does not exist: {config_path}", file=sys.stderr)
        return 2
    if not args.remove and not module_path.is_file():
        print(f"module does not exist; build it first: {module_path}",
              file=sys.stderr)
        return 2

    with config_path.open(encoding="utf-8") as source:
        config = json.load(source)
    before = json.dumps(config, sort_keys=True)
    modules = config.setdefault("modules", [])
    module_text = str(module_path)

    if args.remove:
        config["modules"] = [item for item in modules
                             if pathlib.Path(item).expanduser().resolve() !=
                             module_path]
        config.setdefault("moduleInstances", {}).pop(INSTANCE_NAME, None)
        if config.get("source") == SOURCE_NAME:
            config["source"] = "Audio"
    else:
        resolved = {str(pathlib.Path(item).expanduser().resolve())
                    for item in modules}
        if module_text not in resolved:
            modules.append(module_text)
        config.setdefault("moduleInstances", {})[INSTANCE_NAME] = {
            "enabled": True,
            "module": MODULE_NAME,
        }
        if args.select:
            config["source"] = SOURCE_NAME
            config["frequency"] = 789000.0
            config["centerTuning"] = False
            for name in config.get("vfoOffsets", {}):
                config["vfoOffsets"][name] = 0.0

    after = json.dumps(config, sort_keys=True)
    if before == after:
        print(f"SDR++ configuration already current: {config_path}")
        return 0

    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    backup = config_path.with_name(config_path.name + f".bak-{stamp}")
    shutil.copy2(config_path, backup)
    atomic_write(config_path, json.dumps(config, indent=4) + "\n")
    action = "removed from" if args.remove else "registered in"
    print(f"Dream Baby SDR {action} {config_path}")
    print(f"backup: {backup}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
