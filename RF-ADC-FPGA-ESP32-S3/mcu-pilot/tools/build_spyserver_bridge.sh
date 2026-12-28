#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
source_dir=${SPYSERVER_CLIENT_DIR:-"$repo_root/mcu-pilot/host/spyserver_client"}
output_dir="$repo_root/mcu-pilot/build/spyserver-client"

if [ ! -f "$source_dir/ss_client.cc" ]; then
    echo "SpyServer client source not found at $source_dir" >&2
    echo "Set SPYSERVER_CLIENT_DIR to the spyserver_client checkout." >&2
    exit 1
fi

mkdir -p "$output_dir"
samplerate_cflags=$(pkg-config --cflags samplerate)
samplerate_libs=$(pkg-config --libs samplerate)
# Deliberate word splitting: pkg-config returns one or more compiler flags.
# shellcheck disable=SC2086
c++ -std=c++17 -O3 -Wall -I"$source_dir" $samplerate_cflags \
    "$source_dir/ss_client.cc" \
    "$source_dir/ss_client_if.cc" \
    "$source_dir/tcp_client.cc" \
    -pthread $samplerate_libs \
    -o "$output_dir/ss_client"

echo "Built $output_dir/ss_client"
