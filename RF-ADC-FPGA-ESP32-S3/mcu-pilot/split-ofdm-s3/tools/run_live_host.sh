#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
client="${SPYSERVER_CLIENT_BIN:-$repo_root/mcu-pilot/build/spyserver-client/ss_client}"
dream="${SPLIT_HOST_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/dream}"
iq_shift="${SPLIT_IQ_SHIFT_BIN:-$repo_root/mcu-pilot/split-ofdm-s3/build/host/iq_shift_q15}"
spy_host="${SPYSERVER_HOST:-192.168.1.53}"
spy_port="${SPYSERVER_PORT:-5555}"
frequency="${SPYSERVER_FREQUENCY:-778000}"
sample_rate="${SPYSERVER_SAMPLE_RATE:-24000}"
# Match the proven P4 firmware by default. Set SPYSERVER_GAIN to an explicitly
# empty value to preserve a gain owned by another SpyServer controller.
gain="${SPYSERVER_GAIN-8}"
digital_gain="${SPYSERVER_DIGITAL_GAIN:-0}"
frontend_offset="${DREAM_FRONTEND_OFFSET_HZ:-5000}"
frontend_gain_shift="${DREAM_FRONTEND_GAIN_SHIFT:-4}"
split_stage="${DREAM_SPLIT_STAGE:-equalized}"
host_log="${DREAM_SPLIT_HOST_LOG:-/dev/null}"
: "${DREAM_SPLIT_TARGET:?set DREAM_SPLIT_TARGET to the S3 address, e.g. 192.168.1.42:7373}"

case "$split_stage" in
  equalized|ofdm) ;;
  *) echo "DREAM_SPLIT_STAGE must be equalized or ofdm" >&2; exit 2 ;;
esac

pipe_dir=$(mktemp -d "${TMPDIR:-/tmp}/dream-split-ofdm.XXXXXX")
# Dream infers raw-IQ channel count and source rate from this suffix.  A plain
# .iq name means 48 ksps and would make the file adapter resample our 24 ksps
# SpyServer stream before the explicitly clock-locked receiver sees it.
fifo="$pipe_dir/live.iq24"

cleanup() {
  trap - EXIT HUP INT TERM
  if [ -n "${dream_pid:-}" ]; then
    kill -TERM "$dream_pid" 2>/dev/null || true
    wait "$dream_pid" 2>/dev/null || true
  fi
  if [ -n "${bridge_pid:-}" ]; then
    kill -TERM -"$bridge_pid" 2>/dev/null || true
    wait "$bridge_pid" 2>/dev/null || true
  fi
  rm -f "$fifo"
  rmdir "$pipe_dir" 2>/dev/null || true
}
trap cleanup EXIT HUP INT TERM

if [ ! -x "$client" ]; then
  echo "SpyServer client missing; run ./mcu-pilot/tools/build_spyserver_bridge.sh" >&2
  exit 1
fi
if [ ! -x "$dream" ]; then
  echo "host frontend missing; run ./mcu-pilot/split-ofdm-s3/tools/build_host.sh" >&2
  exit 1
fi
if [ ! -x "$iq_shift" ]; then
  echo "IQ shifter missing; run ./mcu-pilot/split-ofdm-s3/tools/build_host.sh" >&2
  exit 1
fi
if [ "$sample_rate" != 24000 ]; then
  echo "the split pilot is deliberately qualified at 24000 samples/s" >&2
  exit 2
fi

mkfifo "$fifo"
if [ "$split_stage" = equalized ]; then
  echo "SpyServer $spy_host:$spy_port @ $frequency Hz -> host sync/FFT/channel/equalize -> $DREAM_SPLIT_TARGET"
else
  echo "SpyServer $spy_host:$spy_port @ $frequency Hz -> host sync/FFT -> $DREAM_SPLIT_TARGET"
fi
echo "P4-matched frontend: complex mix ${frontend_offset} Hz, Q15 gain shift ${frontend_gain_shift}"
if [ -n "$gain" ]; then
  echo "Airspy RF gain override=$gain; numerical SpyServer digital gain=${digital_gain} dB"
else
  echo "Airspy RF gain=preserve; numerical SpyServer digital gain=${digital_gain} dB"
fi

run_client() {
  if [ -n "$gain" ]; then
    "$client" -r "$spy_host" -q "$spy_port" -f "$frequency" \
      -s "$sample_rate" -g "$gain" -j "$digital_gain" iq -
  else
    "$client" -r "$spy_host" -q "$spy_port" -f "$frequency" \
      -s "$sample_rate" -j "$digital_gain" iq -
  fi
}
# Keep a pipe adapter between the C++ stream and the FIFO. libc++ changes its
# buffering when stdout is a FIFO directly, which can stall or terminate a
# long-running live feed. The grouped pipeline also lets cleanup stop both
# processes together.
set -m
(
  {
    while :; do
      run_client || true
      echo "SpyServer disconnected; reconnecting in one second" >&2
      sleep 1
    done
  } | "$iq_shift" "$sample_rate" "$frontend_offset" \
        "$frontend_gain_shift" | dd of="$fifo" bs=65536 2>/dev/null
) &
bridge_pid=$!
set +m

DREAM_SPLIT_STAGE="$split_stage" DREAM_SPLIT_TARGET="$DREAM_SPLIT_TARGET" \
  "$dream" -c 6 --sigsrate 24000 -I "$fifo" -m 0 -b 0 \
    >"$host_log" 2>&1 &
dream_pid=$!
set +e
while kill -0 "$dream_pid" 2>/dev/null && \
      kill -0 "$bridge_pid" 2>/dev/null; do
  sleep 1
done

if ! kill -0 "$bridge_pid" 2>/dev/null; then
  wait "$bridge_pid"
  status=$?
  bridge_pid=
  echo "SpyServer bridge stopped (status $status); stopping Dream" >&2
else
  wait "$dream_pid"
  status=$?
  dream_pid=
fi
set -e
exit "$status"
