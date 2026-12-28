#!/usr/bin/env python3
"""Compare complete host/MCU AU and optional FEC qualification traces."""
import argparse
import re
from pathlib import Path


def records(path, marker):
    result = {}
    for line in Path(path).read_text().splitlines():
        match = re.search(r"\b" + marker + r" index=(\d+)\s+(.*)", line)
        if match:
            index = int(match[1])
            if index in result:
                raise ValueError(f"duplicate {marker} index {index} in {path}")
            result[index] = dict(re.findall(r"(\w+)=(\S+)", match[2]))
    return result


def compare(left, right, marker, fields):
    a, b = records(left, marker), records(right, marker)
    if not a and not b:
        return
    missing = set(a) ^ set(b)
    print(f"{marker}: host={len(a)} MCU={len(b)} missing={len(missing)} first={sorted(missing)[:16]}")
    for field in fields:
        differences = [i for i in sorted(set(a) & set(b))
                       if a[i].get(field) != b[i].get(field)]
        print(f"  {field}: {len(differences)} differences; first={differences[:16]}")
    if marker == "FEC_TRACE":
        inconsistent = [i for i in sorted(set(a) & set(b))
                        if a[i].get("branch") == b[i].get("branch")
                        and a[i].get("rows") == b[i].get("rows")
                        and a[i].get("output") != b[i].get("output")]
        print(f"  identical branch metrics / different output: {inconsistent}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("mcu")
    args = parser.parse_args()
    compare(args.host, args.mcu, "FFAU", ("bytes", "input", "result", "samples"))
    compare(args.host, args.mcu, "FEC_TRACE", ("rows", "bits", "input", "branch", "output"))
    a, b = records(args.host, "AU_BYTES"), records(args.mcu, "AU_BYTES")
    for index in sorted(set(a) & set(b)):
        left, right = bytes.fromhex(a[index]["hex"]), bytes.fromhex(b[index]["hex"])
        if left == right:
            continue
        delta = [(i, x, y, (x ^ y).bit_count())
                 for i, (x, y) in enumerate(zip(left, right)) if x != y]
        print(f"AU {index}: lengths={len(left)}/{len(right)}, changed bytes={delta}")


if __name__ == "__main__":
    main()
