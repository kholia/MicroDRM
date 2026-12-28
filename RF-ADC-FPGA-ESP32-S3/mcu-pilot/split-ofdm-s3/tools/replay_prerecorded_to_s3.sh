#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
fixture="${SPLIT_IQ_FIXTURE:-$repo_root/mcu-pilot/assets/spyserver_778k_24k.cs8}"
host_bin="${SPLIT_HOST_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream}"
capture_seconds="${SPLIT_REPLAY_CAPTURE_SECONDS:-20}"
stage="${DREAM_SPLIT_STAGE:-equalized}"
host_log="${DREAM_SPLIT_HOST_LOG:-/dev/null}"
replayer="$repo_root/mcu-pilot/split-ofdm-s3/tools/replay_ofdm_capture.py"
timeout_bin=$(command -v gtimeout || command -v timeout || true)

: "${DREAM_SPLIT_TARGET:?set DREAM_SPLIT_TARGET to the S3 address, e.g. 192.168.1.57:7373}"
test -n "$timeout_bin" || { echo "GNU timeout/gtimeout is required" >&2; exit 2; }
command -v sox >/dev/null || { echo "sox is required" >&2; exit 2; }
test -x "$host_bin" || {
  echo "host frontend missing; run make build-split-ofdm-host" >&2
  exit 1
}
test -f "$fixture" || { echo "IQ fixture not found: $fixture" >&2; exit 1; }
case "$stage" in
  equalized|ofdm) ;;
  *) echo "DREAM_SPLIT_STAGE must be equalized or ofdm" >&2; exit 2 ;;
esac
case "$capture_seconds" in
  ''|*[!0-9]*) echo "SPLIT_REPLAY_CAPTURE_SECONDS must be an integer" >&2; exit 2 ;;
esac

work=$(mktemp -d "${TMPDIR:-/tmp}/dream-split-replay.XXXXXX")
cleanup() {
  trap - EXIT HUP INT TERM
  rm -f "$work/replay.iq24" "$work/ofdm.frames"
  rmdir "$work" 2>/dev/null || true
}
trap cleanup EXIT HUP INT TERM

sox -q -t raw -r 24000 -e signed-integer -b 8 -c 2 "$fixture" \
  -t raw -L -r 24000 -e signed-integer -b 16 -c 2 "$work/replay.iq24"

echo "Capturing $stage frames from the known-good 778 kHz IQ fixture"
echo "Monitor the board separately with: make monitor ESP_PORT=/dev/cu.usbmodemXXXX"
set +e
DREAM_SPLIT_STAGE="$stage" DREAM_SPLIT_CAPTURE="$work/ofdm.frames" \
  "$timeout_bin" -s TERM -k 2 "$capture_seconds" \
  "$host_bin" -c 6 --sigsrate 24000 -I "$work/replay.iq24" -m 0 -b 0 \
  >"$host_log" 2>&1
status=$?
set -e

# GNU timeout returns 124, or 137 when Dream needs the two-second kill grace.
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ] && [ "$status" -ne 137 ]; then
  echo "prerecorded frontend failed (status $status); host log: $host_log" >&2
  exit "$status"
fi
test -s "$work/ofdm.frames" || {
  echo "frontend produced no frames; host log: $host_log" >&2
  exit 1
}

echo "Replaying captured frames at the DRM symbol cadence -> $DREAM_SPLIT_TARGET"
python3 "$replayer" "$work/ofdm.frames" "$DREAM_SPLIT_TARGET"
echo "Prerecorded hardware replay complete"
