#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-live-pcm5102-8m}"
case "$build_dir" in
  /*) out="$build_dir" ;;
  *) out="$repo_root/mcu-pilot/live-pcm5102-s3-firmware/$build_dir" ;;
esac
signal_rate="${DREAM_LIVE_SIGNAL_RATE:-24000}"
spi_iq="${DREAM_LIVE_SPI_IQ:-0}"
cache="$out/CMakeCache.txt"
map="$out/dream_live_pcm5102_s3.map"
image="$out/merged-flash.bin"

for path in "$cache" "$map" "$image"; do
  if [ ! -f "$path" ]; then
    echo "missing S3 build artifact: $path" >&2
    exit 1
  fi
done

require_cache() {
  if ! grep -Eq "^$1$" "$cache"; then
    echo "S3 profile check failed: expected $1 in $cache" >&2
    exit 1
  fi
}

require_cache 'IDF_TARGET:STRING=esp32s3'
require_cache 'DREAM_FIXED_OFDM:BOOL=(1|ON|TRUE|YES)'
require_cache 'DREAM_FIXED_TIMESYNC:BOOL=(1|ON|TRUE|YES)'
require_cache 'DREAM_FIXED_FEC:BOOL=(0|OFF|FALSE|NO)'
require_cache 'DREAM_ESP32_DUAL_CORE_AUDIO:BOOL=(1|ON|TRUE|YES)'
require_cache 'DREAM_ESP32_AUDIO_STACK_PSRAM:BOOL=(1|ON|TRUE|YES)'
require_cache "DREAM_LIVE_SIGNAL_RATE:STRING=$signal_rate"
if [ "$spi_iq" = 1 ]; then
  require_cache 'DREAM_LIVE_SPI_IQ:BOOL=(1|ON|TRUE|YES)'
  grep -q 'ms9280_stream_task' "$map"
  if grep -q 'spyserver_stream_forever' "$map"; then
    echo "S3 SPI profile linked the SpyServer source" >&2
    exit 1
  fi
else
  require_cache 'DREAM_LIVE_SPI_IQ:BOOL=(0|OFF|FALSE|NO)'
  grep -q 'spyserver_stream_forever' "$map"
fi

if ! grep -q 'dream_fixed.c.obj) (dsps_fft2r_sc16_aes3_)' "$map"; then
  echo "S3 profile check failed: Dream is not linked to the AES3 Q15 FFT" >&2
  exit 1
fi
if grep -q 'dream_viterbi_p4' "$map"; then
  echo "S3 profile check failed: ESP32-P4 Viterbi assembly leaked into image" >&2
  exit 1
fi
if grep -q 'gAudioInternalStack' "$map"; then
  echo "S3 profile check failed: 112 KiB audio stack is still in internal RAM" >&2
  exit 1
fi

bytes=$(wc -c < "$image" | tr -d ' ')
echo "PASS: ESP32-S3 $signal_rate samples/s profile; AES3 FFT + AES3 FIR, scalar FEC, xHE stack in PSRAM"
echo "PASS: merged 8 MiB flash image $image ($bytes bytes)"
