#!/bin/sh
set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
reference="$project_root/build/verilator/reference/fft576/ofdm.frames"
candidate="${1:-$project_root/build/verilator/candidate/mode-a-ofdm.frames}"
aligned="$project_root/build/verilator/reference/mode-a-aligned.frames"
expected=9c098605f237a5cb
frames=444

test -s "$reference" || { echo "Dream OFDM reference missing: $reference" >&2; exit 2; }
test -s "$candidate" || { echo "FPGA Mode-A candidate missing: $candidate" >&2; exit 2; }
python3 "$project_root/tools/trim_ofdm_capture.py" "$reference" "$aligned" \
  --start 114 --count "$frames"

EXPECTED_PCM_HASH="$expected" EXPECTED_PCM_SAMPLES=768000 \
  "$project_root/tools/verify_host_pcm_parity.sh" "$aligned"
EXPECTED_PCM_HASH="$expected" EXPECTED_PCM_SAMPLES=768000 \
  "$project_root/tools/verify_host_pcm_parity.sh" "$candidate"
echo "PASS: Dream and autonomous Q15 FPGA frontends converge on PCM hash=$expected"
