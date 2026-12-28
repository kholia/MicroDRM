#!/bin/sh
set -eu
(set -o pipefail) 2>/dev/null && set -o pipefail

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
client=${SPYSERVER_CLIENT_BIN:-"$repo_root/mcu-pilot/build/spyserver-client/ss_client"}
dream=${DREAM_BIN:-"$repo_root/mcu-pilot/build/portable-host-audio/dream"}
host=${SPYSERVER_HOST:-rpi.local}
port=${SPYSERVER_PORT:-5555}
frequency=${SPYSERVER_FREQUENCY:-778000}
sample_rate=${SPYSERVER_SAMPLE_RATE:-192000}
gain=${SPYSERVER_GAIN:-8}
audio_device=${DREAM_AUDIO_DEVICE:-default}
audio_sample_rate=${DREAM_AUDIO_SAMPLE_RATE:-48000}
rt_priority=${DREAM_RT_PRIORITY:-1}
output=${OUTPUT_WAV:-}
pipe_dir=$(mktemp -d "${TMPDIR:-/tmp}/dream-spyserver.XXXXXX")
fifo="$pipe_dir/live.iq192"
server_address=$host

# The vendored Asio client uses unicast DNS and cannot resolve Bonjour-only
# .local names on macOS. Resolve those through the system mDNS cache first.
case "$host" in
    *.local)
        if command -v dscacheutil >/dev/null 2>&1; then
            resolved=$(dscacheutil -q host -a name "$host" | \
                awk '/ip_address:/ { print $2; exit }')
            if [ -n "$resolved" ]; then
                server_address=$resolved
            fi
        fi
        ;;
esac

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
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

if [ ! -x "$client" ]; then
    echo "SpyServer bridge missing: run ./mcu-pilot/tools/build_spyserver_bridge.sh" >&2
    exit 1
fi
if [ ! -x "$dream" ]; then
    echo "PortAudio-enabled Dream host binary not found at $dream" >&2
    echo "Build it with: DREAM_HOST_AUDIO=1 DREAM_FIXED_OFDM=1 ./mcu-pilot/tools/build_portable_host.sh" >&2
    exit 1
fi

mkfifo "$fifo"
echo "Streaming $host ($server_address):$port at $frequency Hz -> Dream channel 4 -> $audio_device at ${audio_sample_rate} Hz"
if [ -n "$output" ]; then
    echo "Also recording decoded PCM to $output"
fi

run_dream() {
    if [ "$rt_priority" = 1 ] && [ "$(uname -s)" = Darwin ] && \
            [ -x /usr/sbin/taskpolicy ]; then
        echo "Dream scheduling: macOS latency/throughput QoS tier 0"
        exec /usr/sbin/taskpolicy -l 0 -t 0 "$dream" "$@"
    fi
    exec "$dream" "$@"
}

# Keep the stdout pipe adapter: libc++ stream buffering behaves differently
# when stdout is a FIFO directly. Monitor mode gives this grouped pipeline its
# own process group, allowing cleanup to stop both the client and adapter.
set -m
(
    "$client" -r "$server_address" -q "$port" -f "$frequency" -s "$sample_rate" \
        -g "$gain" iq - | dd of="$fifo" bs=65536 2>/dev/null
) &
bridge_pid=$!
set +m

if [ -n "$output" ]; then
    run_dream -c 4 --sigsrate "$sample_rate" -I "$fifo" \
        -O "$audio_device" --audsrate "$audio_sample_rate" \
        -m 0 -b 0 -w "$output" &
else
    run_dream -c 4 --sigsrate "$sample_rate" -I "$fifo" \
        -O "$audio_device" --audsrate "$audio_sample_rate" \
        -m 0 -b 0 &
fi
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
