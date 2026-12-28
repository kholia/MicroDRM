#!/usr/bin/env python3
"""Merge Clang SARIF reports and reject diagnostics outside a baseline."""

import argparse
import hashlib
import json
from pathlib import Path
import sys


def normalized_uri(uri: str, root: Path) -> str:
    prefix = "file://"
    value = uri[len(prefix):] if uri.startswith(prefix) else uri
    path = Path(value)
    try:
        return path.resolve().relative_to(root).as_posix()
    except (OSError, ValueError):
        return path.as_posix()


def fingerprint(result: dict, root: Path) -> str:
    location = {}
    locations = result.get("locations", [])
    if locations:
        physical = locations[0].get("physicalLocation", {})
        artifact = physical.get("artifactLocation", {})
        region = physical.get("region", {})
        location = {
            "uri": normalized_uri(artifact.get("uri", ""), root),
            "line": region.get("startLine", 0),
            "column": region.get("startColumn", 0),
        }
    identity = {
        "rule": result.get("ruleId", ""),
        "message": result.get("message", {}).get("text", ""),
        "location": location,
    }
    encoded = json.dumps(identity, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(encoded.encode("utf-8")).hexdigest()[:20]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("reports", nargs="+", type=Path)
    parser.add_argument("--root", required=True, type=Path)
    parser.add_argument("--baseline", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--write-baseline", action="store_true")
    args = parser.parse_args()

    root = args.root.resolve()
    with args.baseline.open(encoding="utf-8") as stream:
        baseline = set(json.load(stream).get("fingerprints", []))

    runs = []
    findings = []
    for report_path in args.reports:
        with report_path.open(encoding="utf-8") as stream:
            report = json.load(stream)
        for run in report.get("runs", []):
            for result in run.get("results", []):
                finding_id = fingerprint(result, root)
                result.setdefault("partialFingerprints", {})[
                    "dream/v1"
                ] = finding_id
                findings.append((finding_id, result, report_path))
            runs.append(run)

    merged = {
        "$schema": "https://json.schemastore.org/sarif-2.1.0.json",
        "version": "2.1.0",
        "runs": runs,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8") as stream:
        json.dump(merged, stream, indent=2)
        stream.write("\n")

    current = {finding_id for finding_id, _, _ in findings}
    if args.write_baseline:
        reviewed = {
            "description": (
                "Reviewed legacy Clang analyzer findings. New fingerprints "
                "fail analyze-clang."
            ),
            "fingerprints": sorted(current),
        }
        with args.baseline.open("w", encoding="utf-8") as stream:
            json.dump(reviewed, stream, indent=2)
            stream.write("\n")
        print(f"Wrote {len(current)} fingerprints to {args.baseline}")
        return 0

    new_ids = current - baseline
    stale_ids = baseline - current
    print(
        f"Clang analyzer: {len(args.reports)} translation units, "
        f"{len(current)} findings, {len(new_ids)} new, "
        f"{len(stale_ids)} stale baseline entries"
    )
    for finding_id, result, report_path in findings:
        if finding_id not in new_ids:
            continue
        message = result.get("message", {}).get("text", "diagnostic")
        print(f"NEW {finding_id} {report_path}: {message}", file=sys.stderr)
    return 1 if new_ids else 0


if __name__ == "__main__":
    raise SystemExit(main())
