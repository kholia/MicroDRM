#!/usr/bin/env python3
"""Package non-empty V3F flash LOAD sections, never a RAM-address gap."""
import argparse
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--objdump", required=True)
    parser.add_argument("--objcopy", required=True)
    parser.add_argument("elf")
    parser.add_argument("output")
    args = parser.parse_args()
    headers = subprocess.check_output([args.objdump, "-h", args.elf], text=True)
    sections = []
    current = None
    for line in headers.splitlines():
        match = re.match(r"\s*\d+\s+(\S+)\s+([0-9a-fA-F]+)\s+"
                         r"[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+", line)
        if match:
            current = (match[1], int(match[2], 16), int(match[3], 16))
        elif current and "LOAD" in [flag.strip() for flag in line.split(",")]:
            name, size, lma = current
            if size:
                if lma + size > 0x10000:
                    raise SystemExit(f"V3F section {name} exceeds 64 KiB flash")
                sections.extend(["-j", name])
            current = None
    if not sections:
        raise SystemExit("No non-empty V3F LOAD sections found")
    subprocess.run([args.objcopy, "-O", "binary", "--gap-fill", "0xff",
                    "--pad-to", "0x10000", *sections, args.elf, args.output],
                   check=True)


if __name__ == "__main__":
    main()
