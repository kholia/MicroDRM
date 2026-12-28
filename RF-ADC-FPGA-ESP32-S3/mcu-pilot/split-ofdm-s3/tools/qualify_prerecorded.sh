#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
fixture="${SPLIT_IQ_FIXTURE:-$repo_root/mcu-pilot/assets/spyserver_778k_24k.cs8}"
host_bin="$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream"
codec_build="$repo_root/mcu-pilot/build/split-ofdm-host-codec"
runner_build="$repo_root/mcu-pilot/split-ofdm-s3/build/qualification"
runner="$runner_build/dream"
timeout_bin=$(command -v gtimeout || command -v timeout || true)
test -n "$timeout_bin" || { echo "GNU timeout/gtimeout is required" >&2; exit 2; }
command -v sox >/dev/null || { echo "sox is required" >&2; exit 2; }

"$repo_root/mcu-pilot/split-ofdm-s3/tools/build_host.sh"
BUILD_DIR="$runner_build" LIBXAAC_BUILD_DIR="$codec_build" \
  DREAM_QUALIFICATION_RUNNER=1 DREAM_FIXED_FEC=1 \
  "$repo_root/mcu-pilot/tools/build_portable_host.sh"

work=$(mktemp -d "${TMPDIR:-/tmp}/dream-split-qualify.XXXXXX")
cleanup() {
  trap - EXIT HUP INT TERM
  rm -f "$work/replay.iq24" "$work/ofdm.frames" "$work/host.log"
  rmdir "$work" 2>/dev/null || true
}
trap cleanup EXIT HUP INT TERM

sox -q -t raw -r 24000 -e signed-integer -b 8 -c 2 "$fixture" \
  -t raw -L -r 24000 -e signed-integer -b 16 -c 2 "$work/replay.iq24"
DREAM_SPLIT_STAGE="${DREAM_SPLIT_STAGE:-equalized}" \
DREAM_SPLIT_CAPTURE="$work/ofdm.frames" \
  "$timeout_bin" -k 2 20 "$host_bin" -c 6 --sigsrate 24000 \
  -I "$work/replay.iq24" -m 0 -b 0 >"$work/host.log" 2>&1 || true
test -s "$work/ofdm.frames" || {
  tail -40 "$work/host.log" >&2
  echo "host produced no OFDM frames" >&2
  exit 1
}
rg 'split-ofdm:' "$work/host.log" || true
"$runner" --ofdm-wire "$work/ofdm.frames" 24000
