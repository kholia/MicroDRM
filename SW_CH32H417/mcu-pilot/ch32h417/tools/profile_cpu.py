#!/usr/bin/env python3
"""Measure interval CPU/component timings from CH32 USB profiler snapshots.

Legacy firmware reports bounds because its input stage contains blocking waits.
Firmware with rf-input-wait/pcm-wait counters permits wait-adjusted accounting.
Nested diagnostic stages are displayed separately, never added to their parents.
"""
import argparse
from dataclasses import dataclass, field
import json
from pathlib import Path
import time
import sys

EXCLUSIVE = ("input", "input-resample", "frequency-sync", "time-sync", "ofdm-fft",
             "pilot-sync", "channel-estimate", "cell-demap", "fac-sdc-msc", "split",
             "utilize", "audio-worker", "pcm-output")
PARENTS = {"fec-metric": "fac-sdc-msc", "fec-deinterleave": "fac-sdc-msc",
           "fec-viterbi": "fac-sdc-msc", "fec-reencode": "fac-sdc-msc",
           **{name: "channel-estimate" for name in ("chan-time-interpolate", "chan-time-track",
                "chan-freq-interpolate", "chan-equalize", "chan-snr-stats")},
           "audio-module": "utilize", "xhe-codec": "audio-module"}


def fields(line):
    return dict(item.split("=", 1) for item in line.split() if "=" in item)


@dataclass
class Snapshot:
    stages: dict = field(default_factory=dict)
    host_time: float | None = None
    meta: dict = field(default_factory=dict)
    status: dict = field(default_factory=dict)


def analyze(before, after, core_hz=400_000_000):
    missing = set(EXCLUSIVE) - after.stages.keys()
    if missing:
        raise ValueError(f"incomplete snapshot: missing {sorted(missing)}")
    if before and before.stages.keys() != after.stages.keys():
        raise ValueError("snapshot stage sets differ; incomplete capture or firmware changed")
    core_hz = int(after.meta.get("core_hz", core_hz))
    stages = {}
    for name, values in after.stages.items():
        old = before.stages.get(name, {}) if before else {}
        cycles = values["kcycles"] * 1000 - old.get("kcycles", 0) * 1000
        calls = values["calls"] - old.get("calls", 0)
        if cycles < 0 or calls < 0:
            raise ValueError("profiler reset/counter wrap during measurement; take a new interval")
        stages[name] = {"cycles": cycles, "calls": calls,
                        "average_ms": cycles / calls / core_hz * 1000 if calls else None,
                        "lifetime_peak_ms": values["kmax"] * 1000 / core_hz * 1000}
    elapsed = None
    clock_source = "none (cumulative breakdown only)"
    if before and before.meta and after.meta:
        if before.meta.get("core_hz") != after.meta.get("core_hz"):
            raise ValueError("core clock changed during measurement")
        if any(before.meta.get(key) != after.meta.get(key) for key in ("bank_samples", "sample_rate_hz")):
            raise ValueError("RF sample clock changed during measurement")
        blocks = (int(after.meta["adc_blocks"]) - int(before.meta["adc_blocks"])) & 0xffffffff
        elapsed = blocks * int(after.meta["bank_samples"]) / int(after.meta["sample_rate_hz"])
        clock_source = "ADC sample clock"
    elif before and before.host_time is not None and after.host_time is not None:
        elapsed = after.host_time - before.host_time
        clock_source = "host request interval (approximate; includes USB/request scheduling jitter)"
    if elapsed is not None and elapsed <= 0:
        raise ValueError("nonpositive measurement interval")
    total = sum(stages[name]["cycles"] for name in EXCLUSIVE)
    non_io = total - stages["input"]["cycles"] - stages["pcm-output"]["cycles"]
    waits_available = all(name in stages for name in ("rf-input-wait", "pcm-wait"))
    waited = sum(stages[name]["cycles"] for name in ("rf-input-wait", "pcm-wait")) if waits_available else None
    wall_idle = before and all(
        snap.meta.get("version") == "4" for snap in (before, after))
    if not wall_idle and waited is not None and waited > total:
        raise ValueError("wait counters exceed parent stages; retake the snapshot interval")
    budget = elapsed * core_hz if elapsed else None
    for name, row in stages.items():
        row["percent_stage_total"] = row["cycles"] / total * 100 if total else 0
        row["percent_wall"] = row["cycles"] / budget * 100 if budget else None
        row["parent"] = PARENTS.get(name)
        if row["parent"] in stages:
            parent_cycles = stages[row["parent"]]["cycles"]
            row["percent_parent"] = row["cycles"] / parent_cycles * 100 if parent_cycles else 0
    # V5F's core-cycle stages already exclude clock-gated sleep. Version 4
    # supplies independent timer-based idle intervals in core-cycle units.
    accounted = total if wall_idle else (total - waited if waited is not None else None)
    result = {"elapsed_seconds": elapsed, "clock_source": clock_source, "core_hz": core_hz,
              "wait_counters_available": waits_available,
              "compute_lower_percent": non_io / budget * 100 if budget else None,
              "io_inclusive_percent": total / budget * 100 if budget else None,
              "wait_adjusted_percent": accounted / budget * 100 if budget and accounted is not None else None,
              "stages": stages, "status": after.status}
    if wall_idle and budget and waited is not None:
        if waited > budget:
            raise ValueError("wall idle exceeds the ADC time interval; retake the snapshot")
        result["v5f_busy_percent"] = 100 * (budget - waited) / budget
    if before:
        shared = before.status.keys() & after.status.keys()
        deltas = {name: int(after.status[name]) - int(before.status[name])
                  for name in ("iqr", "aov") if name in shared}
        pcm_before = before.status.get("pcm", "").split("/")
        pcm_after = after.status.get("pcm", "").split("/")
        if len(pcm_before) >= 4 and len(pcm_after) >= 4:
            # samples/submitted/completed/underruns/waits/dropped
            deltas["pcm_underruns"] = int(pcm_after[3]) - int(pcm_before[3])
        if any(delta < 0 for delta in deltas.values()):
            raise ValueError("receiver restarted during measurement")
        result["counter_deltas"] = deltas
    return result


def report(result):
    duration = result["elapsed_seconds"]
    print(f"V5F {result['core_hz']/1e6:g} MHz; " + (f"window {duration:.3f}s" if duration else "cumulative profile"))
    print("Clock:", result["clock_source"])
    if "v5f_busy_percent" in result:
        print(f"V5F busy estimate from recorded idle cycles: {result['v5f_busy_percent']:.1f}%")
    if result["wait_adjusted_percent"] is not None:
        label = ("Accounted active stage cycles" if "v5f_busy_percent" in result
                 else "Accounted compute, excluding measured waits")
        print(f"{label}: {result['wait_adjusted_percent']:.1f}%")
    elif duration:
        print(f"Legacy firmware: compute excluding whole I/O stages {result['compute_lower_percent']:.1f}%; "
              f"I/O-inclusive accounting {result['io_inclusive_percent']:.1f}%.")
        print("These are accounting bounds, not an exact busy/idle meter. RF-wait instrumentation is absent.")
    print("Component                  %wall  %stages    avg ms  peak ever ms")
    for name in sorted(EXCLUSIVE, key=lambda n: result["stages"][n]["cycles"], reverse=True):
        row = result["stages"][name]
        wall = f"{row['percent_wall']:6.1f}" if duration else "     -"
        avg = f"{row['average_ms']:9.3f}" if row["average_ms"] is not None else "        -"
        print(f"{name:26} {wall} {row['percent_stage_total']:8.1f} {avg} {row['lifetime_peak_ms']:13.3f}")
    print("Nested diagnostics (already included above):")
    for name, row in result["stages"].items():
        if row["parent"]:
            print(f"  {name:24} {row['percent_stage_total']:6.1f}% of stages; "
                  f"{row.get('percent_parent', 0):5.1f}% of {row['parent']}")
    if result.get("counter_deltas"):
        print("Interval fault indicators:", result["counter_deltas"])
    if result["status"]:
        print("Receiver:", " ".join(f"{key}={result['status'][key]}" for key in
              ("lock", "snr", "mer", "fault", "iqr", "aov") if key in result["status"]))
    print("Unprofiled work/interrupt attribution is not separately measured; percentages are not clamped to 100%.")


def status_near_profile(status, meta):
    if "adc_blocks" not in meta:
        return bool(status)
    try:
        block = int(status["adc"].split("/")[1])
        snapshot_block = int(meta["adc_blocks"])
    except (KeyError, IndexError, ValueError):
        return False
    # The snapshot and console status may bracket a DMA completion.
    # Do not use a queued status from a different acquisition epoch.
    return ((block - snapshot_block + 1) & 0xffffffff) <= 2


def parse_log(text):
    snapshots = []
    current = None
    host = None
    meta = {}
    status = {}
    for line in text.splitlines():
        values = fields(line)
        if line.startswith("PROFILE_HOST "):
            host = float(values["seconds"])
            meta = {}
            current = None
        elif line.startswith("PROFILE_META "):
            meta = values
        elif line.startswith("DRM "):
            status = values
            if current is not None and status_near_profile(status, current.meta):
                current.status = status.copy()
        elif line.startswith("PROFILE stage="):
            if values["stage"] == "input":
                matching = status if status_near_profile(status, meta) else {}
                current = Snapshot(host_time=host, meta=meta.copy(), status=matching.copy())
                snapshots.append(current)
            if current is not None:
                current.stages[values["stage"]] = {key: int(values[key]) for key in ("calls", "kcycles", "kmax")}
    return snapshots


def snapshot(port, log):
    from capture_audio import StreamParser
    lines = []
    def console(data):
        for line in data.decode("utf-8", errors="replace").splitlines():
            lines.append(line)
            if log:
                log.write(line + "\n"); log.flush()
    stream = StreamParser(console)
    marker = f"PROFILE_HOST seconds={time.monotonic():.9f}"
    lines.append(marker)
    if log:
        log.write(marker + "\n"); log.flush()
    port.write(b"~s~p")
    deadline = time.monotonic() + 15
    complete_at = None
    while time.monotonic() < deadline:
        stream.feed(port.read(port.in_waiting or 1))
        snapshots = parse_log("\n".join(lines))
        if snapshots and "graph-init" in snapshots[-1].stages:
            expected = snapshots[-1].meta.get("stages")
            if expected and len(snapshots[-1].stages) < int(expected):
                continue
            if complete_at is None:
                complete_at = time.monotonic() + .3
            if "pcm-wait" in snapshots[-1].stages or time.monotonic() >= complete_at:
                return snapshots[-1]
    raise RuntimeError("incomplete profile response: close other USB readers; older firmware also has a one-shot ~p latch (the profiler firmware fix is required for repeated measurements)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/serial/by-id/usb-wch.cn_CH32H417-if00")
    parser.add_argument("--interval", type=float, default=10)
    parser.add_argument("--core-hz", type=int, default=400_000_000)
    parser.add_argument("--watch", action="store_true")
    parser.add_argument("--from-log", type=Path, help="analyze saved snapshots, without USB")
    parser.add_argument("--log", type=Path)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if args.interval <= 0 or args.core_hz <= 0:
        parser.error("interval and clock must be positive")
    results = []
    def emit(before, after):
        result = analyze(before, after, args.core_hz)
        report(result); results.append(result)
        if args.json:
            args.json.write_text(json.dumps(results, indent=2) + "\n")
    if args.from_log:
        snapshots = parse_log(args.from_log.read_text())
        if not snapshots:
            parser.error("no profiler snapshots in log")
        emit(snapshots[-2] if len(snapshots) > 1 else None, snapshots[-1])
        return
    import contextlib
    import serial
    with contextlib.ExitStack() as stack:
        log = stack.enter_context(args.log.open("w")) if args.log else None
        port = stack.enter_context(serial.Serial(args.port, 115200, timeout=.1, exclusive=True))
        port.reset_input_buffer()
        before = snapshot(port, log)
        try:
            while True:
                # Sleep in short slices so Ctrl-C stays responsive.
                target = before.host_time + args.interval
                while time.monotonic() < target:
                    time.sleep(max(0, min(.1, target - time.monotonic())))
                after = snapshot(port, log)
                emit(before, after)
                if not args.watch:
                    break
                before = after
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(str(error))
