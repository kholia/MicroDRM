#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
output_dir="${WIENER_GOLDEN_DIR:-$repo_root/mcu-pilot/fpga-ms9280-front-end/build/verilator/reference/channel-wiener}"
fixture="${SPLIT_IQ_FIXTURE:-$repo_root/mcu-pilot/assets/spyserver_778k_24k.cs8}"
host="${SPLIT_HOST_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream}"
timeout_bin=$(command -v gtimeout || command -v timeout || true)

test -n "$timeout_bin" || { echo "GNU timeout/gtimeout is required" >&2; exit 2; }
command -v sox >/dev/null || { echo "sox is required" >&2; exit 2; }
test -x "$host" || { echo "host missing: run make build-split-ofdm-host" >&2; exit 2; }
test -s "$fixture" || { echo "IQ fixture missing: $fixture" >&2; exit 2; }

mkdir -p "$output_dir"
input="$output_dir/input-s16.iq24"
sox -q -t raw -r 24000 -e signed-integer -b 8 -c 2 "$fixture" \
  -t raw -L -r 24000 -e signed-integer -b 16 -c 2 "$input"

for stage in timepilots timepilotsfloat wienercoeff delayed channel channelfloat equalized; do
  capture="$output_dir/$stage.frames"
  log="$output_dir/$stage.log"
  rm -f "$capture" "$log"
  set +e
  DREAM_CHANNEL_PROFILE=wiener DREAM_SPLIT_STAGE="$stage" \
    DREAM_SPLIT_CAPTURE="$capture" DREAM_SPLIT_CAPTURE_FRAMES=600 \
    "$timeout_bin" -s TERM -k 2 20 "$host" -c 6 --sigsrate 24000 \
      -I "$input" -m 0 -b 0 >"$log" 2>&1
  status=$?
  set -e
  case "$status" in 0|124|137) ;; *) tail -40 "$log" >&2; exit "$status" ;; esac
  test -s "$capture" || { tail -40 "$log" >&2; exit 1; }
done

for stage in timepilots timepilotsfloat wienercoeff delayed channel channelfloat; do
  python3 "$repo_root/mcu-pilot/fpga-ms9280-front-end/tools/compare_ofdm.py" \
    "$output_dir/$stage.frames" >"$output_dir/$stage-summary.json"
  cat "$output_dir/$stage-summary.json"
done
python3 "$repo_root/mcu-pilot/fpga-ms9280-front-end/tools/compare_equalized.py" \
  "$output_dir/equalized.frames" >"$output_dir/equalized-summary.json"
cat "$output_dir/equalized-summary.json"
