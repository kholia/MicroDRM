#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
work_dir="${CHANNEL_PROFILE_DIR:-$repo_root/mcu-pilot/fpga-ms9280-front-end/build/channel-profiles}"
fixture="${SPLIT_IQ_FIXTURE:-$repo_root/mcu-pilot/assets/spyserver_778k_24k.cs8}"
host="${SPLIT_HOST_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream}"
runner="${QUALIFICATION_RUNNER:-$repo_root/mcu-pilot/build/qualification-runner/dream}"
timeout_bin=$(command -v gtimeout || command -v timeout || true)

test -n "$timeout_bin" || { echo "GNU timeout/gtimeout is required" >&2; exit 2; }
command -v sox >/dev/null || { echo "sox is required" >&2; exit 2; }
test -x "$host" || { echo "host missing: run make build-split-ofdm-host" >&2; exit 2; }
test -x "$runner" || { echo "runner missing: run make build-qualification-runner" >&2; exit 2; }
test -s "$fixture" || { echo "IQ fixture missing: $fixture" >&2; exit 2; }

mkdir -p "$work_dir"
input="$work_dir/input-s16.iq24"
sox -q -t raw -r 24000 -e signed-integer -b 8 -c 2 "$fixture" \
  -t raw -L -r 24000 -e signed-integer -b 16 -c 2 "$input"

for profile in wiener linear-wiener dft-linear linear; do
  capture="$work_dir/$profile.frames"
  log="$work_dir/$profile-dream.log"
  pcm="$work_dir/$profile.pcm"
  result="$work_dir/$profile-result.txt"
  rm -f "$capture" "$log" "$pcm" "$result"
  set +e
  DREAM_CHANNEL_PROFILE="$profile" DREAM_SPLIT_STAGE=equalized \
    DREAM_SPLIT_CAPTURE="$capture" \
    "$timeout_bin" -s TERM -k 2 20 "$host" -c 6 --sigsrate 24000 \
      -I "$input" -m 0 -b 0 >"$log" 2>&1
  status=$?
  set -e
  case "$status" in 0|124|137) ;; *) tail -40 "$log" >&2; exit "$status" ;; esac
  test -s "$capture" || { tail -40 "$log" >&2; exit 1; }
  "$runner" --ofdm-wire "$capture" 24000 "$pcm" | tee "$result"
done
