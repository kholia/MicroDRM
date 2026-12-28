#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
output_dir="${1:-$repo_root/mcu-pilot/fpga-ms9280-front-end/build/verilator/reference}"
fixture="${SPLIT_IQ_FIXTURE:-$repo_root/mcu-pilot/assets/spyserver_778k_24k.cs8}"
host="${SPLIT_HOST_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream}"
capture_seconds="${VERILATOR_REFERENCE_SECONDS:-20}"
timeout_bin=$(command -v gtimeout || command -v timeout || true)

test -n "$timeout_bin" || { echo "GNU timeout/gtimeout is required" >&2; exit 2; }
command -v sox >/dev/null || { echo "sox is required" >&2; exit 2; }
test -x "$host" || {
  echo "host oracle missing; run make build-split-ofdm-host" >&2
  exit 2
}
test -s "$fixture" || { echo "IQ fixture not found: $fixture" >&2; exit 2; }

mkdir -p "$output_dir"
rm -f "$output_dir/input-s16.iq24" "$output_dir/ofdm.frames" \
      "$output_dir/equalized.frames" "$output_dir/ofdm.log" \
      "$output_dir/equalized.log" "$output_dir/ofdm-summary.json" \
      "$output_dir/equalized-summary.json"
sox -q -t raw -r 24000 -e signed-integer -b 8 -c 2 "$fixture" \
  -t raw -L -r 24000 -e signed-integer -b 16 -c 2 \
  "$output_dir/input-s16.iq24"

capture_stage() {
  stage="$1"
  capture="$output_dir/$stage.frames"
  log="$output_dir/$stage.log"
  set +e
  DREAM_SPLIT_STAGE="$stage" DREAM_SPLIT_CAPTURE="$capture" \
    "$timeout_bin" -s TERM -k 2 "$capture_seconds" \
    "$host" -c 6 --sigsrate 24000 -I "$output_dir/input-s16.iq24" \
    -m 0 -b 0 >"$log" 2>&1
  status=$?
  set -e
  case "$status" in
    0|124|137) ;;
    *) tail -40 "$log" >&2; exit "$status" ;;
  esac
  test -s "$capture" || {
    tail -40 "$log" >&2
    echo "Dream produced no $stage reference" >&2
    exit 1
  }
}

capture_stage ofdm
capture_stage equalized
python3 "$repo_root/mcu-pilot/fpga-ms9280-front-end/tools/compare_ofdm.py" \
  "$output_dir/ofdm.frames" >"$output_dir/ofdm-summary.json"
python3 "$repo_root/mcu-pilot/fpga-ms9280-front-end/tools/compare_equalized.py" \
  "$output_dir/equalized.frames" >"$output_dir/equalized-summary.json"
cat "$output_dir/ofdm-summary.json"
cat "$output_dir/equalized-summary.json"
