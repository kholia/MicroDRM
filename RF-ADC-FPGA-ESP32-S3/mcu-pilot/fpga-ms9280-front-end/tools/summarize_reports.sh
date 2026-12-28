#!/bin/sh
set -eu

build_root="${1:-build}"

for target in ag10k ag16k fft576-ag10k fft576-ag16k \
              fft576-pingpong-ag10k channel-linear-ag10k \
              channel-linear-ag16k channel-wiener-ag10k \
              channel-wiener-ag16k equalizer-ag10k equalizer-ag16k \
              equalized-link-ag16k \
              ddc-production-ag10k ddc-production-ag16k; do
    run_log="$build_root/$target/alta_logs/run.log"
    fmax="$build_root/$target/alta_db/fmax.rpt"
    if [ ! -s "$run_log" ] || [ ! -s "$fmax" ]; then
        echo "$target: no completed report; build it first"
        continue
    fi

    echo "$target"
    sed -n '/Packing Statistics/,+8p' "$run_log" | head -9
    sed -n '1,3p' "$fmax"
done
