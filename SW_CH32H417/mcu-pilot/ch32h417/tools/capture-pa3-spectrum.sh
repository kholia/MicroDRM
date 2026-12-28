#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: %s [OUTPUT_DIRECTORY]\n' "${0##*/}"
    printf 'Capture raw PA3 at 2.5 MS/s, plot 950–1050 kHz, and restore the 1 MHz receiver.\n'
}

if [[ ${1:-} == --help || ${1:-} == -h ]]; then
    usage
    exit 0
fi
if (( $# > 1 )) || [[ ${1:-} == -* ]]; then
    usage >&2
    exit 2
fi

tools_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "$tools_dir/../../.." && pwd)
tmp_dir=$(realpath -- "${TMPDIR:-/tmp}")
output_dir=${1:-$(mktemp -d "$tmp_dir/ch32-pa3-spectrum.XXXXXX")}
mkdir -p -- "$output_dir"
output_dir=$(cd -- "$output_dir" && pwd)
port=${CH32_AUDIO_PORT:-/dev/serial/by-id/usb-wch.cn_CH32H417-if00}
receiver_dir=$(realpath -m -- "${CH32_BUILD_DIR:-$repo_root/build/dac}")
spectrum_dir=$tmp_dir/dream-ch32h417-spectrum-2500000-$UID

command -v wlink >/dev/null
python3 -c 'import serial, numpy, matplotlib'

make -C "$repo_root" -j"${JOBS:-4}" build-ch32h417 CH32_BUILD_DIR="$receiver_dir"
make -C "$repo_root" -j"${JOBS:-4}" build-ch32h417-spectrum \
    CH32_BUILD_DIR="$spectrum_dir" CH32_SPECTRUM_ADC_RATE=2500000

flash() {
    wlink --speed medium --chip CH32H41X flash --erase -a 0x08000000 "$1"
}

receiver_image=$receiver_dir/dream-ch32h417-live.bin
spectrum_image=$spectrum_dir/dream-ch32h417-spectrum.bin
test -s "$receiver_image"
test -s "$spectrum_image"

restore_receiver() {
    local result=$?
    if ! flash "$receiver_image"; then
        printf 'Receiver restore failed. Run make -C %q flash-ch32h417 CH32_BUILD_DIR=%q to retry.\n' \
            "$repo_root" "$receiver_dir" >&2
        result=1
    fi
    exit "$result"
}
trap restore_receiver EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

flash "$spectrum_image"
sleep 1
for ((attempt=0; attempt<40; ++attempt)); do
    [[ ! -c "$port" ]] || break
    sleep 0.25
done
if [[ ! -c "$port" ]]; then
    printf 'Spectrum USB port did not appear at %s.\n' "$port" >&2
    exit 1
fi

MPLBACKEND=Agg python3 "$repo_root/mcu-pilot/stm32h743-spectrum/tools/capture_spectrum.py" \
    --port "$port" --captures 16 --fft-size 16384 --min-khz 950 --max-khz 1050 \
    --title 'CH32H417 raw PA3 spectrum at 2.5 MS/s' \
    --output "$output_dir/pa3-spectrum.png" --save-npz "$output_dir/pa3-samples.npz"
printf 'Spectrum: %s\nRaw samples: %s\n' "$output_dir/pa3-spectrum.png" "$output_dir/pa3-samples.npz"
