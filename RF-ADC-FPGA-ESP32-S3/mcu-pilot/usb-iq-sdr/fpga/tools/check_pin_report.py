#!/usr/bin/env python3
"""Fail closed unless a Quartus pin report matches the safe wired header."""

import argparse
import pathlib
import sys


def parse_report(path: pathlib.Path) -> dict[str, tuple[str, str]]:
    pins = {}
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        fields = [field.strip() for field in raw.split(":")]
        if len(fields) >= 3 and fields[1].isdigit():
            pins[fields[0]] = (fields[1], fields[2].lower())
    return pins


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("report", type=pathlib.Path)
    parser.add_argument("expected", nargs="+",
                        help="signal=pin,direction")
    args = parser.parse_args()
    pins = parse_report(args.report)
    failures = []
    for specification in args.expected:
        signal, expected = specification.split("=", 1)
        pin, direction = expected.split(",", 1)
        actual = pins.get(signal)
        if actual != (pin, direction.lower()):
            failures.append(
                f"{signal}: expected PIN_{pin} {direction}, got {actual}")
    if failures:
        print("UNSAFE/STALE Quartus pin report:", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1
    print(f"pin-safety {args.report}: PASS")
    for specification in args.expected:
        print(f"  {specification}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
