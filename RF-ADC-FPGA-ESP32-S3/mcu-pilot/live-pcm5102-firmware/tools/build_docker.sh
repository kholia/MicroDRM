#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
image="${ESP_IDF_IMAGE:-espressif/idf:release-v6.1}"
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32p4-live-pcm5102}"
sdkconfig="${ESP_SDKCONFIG:-$build_dir/sdkconfig}"
fixed_ofdm="${DREAM_FIXED_OFDM:-1}"
p4_fft_rev1_repair="${DREAM_FIXED_P4_FFT_REV1_REPAIR:-1}"
fixed_fec="${DREAM_FIXED_FEC:-1}"
xhe_error_concealment="${DREAM_XHE_ERROR_CONCEALMENT:-1}"
signal_rate="${DREAM_LIVE_SIGNAL_RATE:-48000}"
spyserver_frequency="${DREAM_LIVE_SPYSERVER_FREQUENCY:-778000}"
iq_ring_ms="${DREAM_LIVE_IQ_RING_MS:-6000}"
pcm_ring_ms="${DREAM_LIVE_PCM_RING_MS:-4000}"

case "$(uname -m)" in
  arm64|aarch64) native_platform=linux/arm64 ;;
  *) native_platform=linux/amd64 ;;
esac
platform="${ESP_IDF_PLATFORM:-$native_platform}"
defaults="${ESP_IDF_SDKCONFIG_DEFAULTS:-sdkconfig.defaults}"

docker run --rm --platform "$platform" \
  -v "$repo_root:/project" \
  -w /project/mcu-pilot/live-pcm5102-firmware \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -e IDF_GIT_SAFE_DIR=/project \
  "$image" \
  idf.py -B "$build_dir" -D IDF_TARGET=esp32p4 \
  -D SDKCONFIG="$sdkconfig" \
  -D SDKCONFIG_DEFAULTS="$defaults" \
  -D DREAM_FIXED_EMULATOR_ANSI=0 \
  -D DREAM_FIXED_OFDM="$fixed_ofdm" \
  -D DREAM_FIXED_P4_FFT_REV1_REPAIR="$p4_fft_rev1_repair" \
  -D DREAM_FIXED_FEC="$fixed_fec" \
  -D DREAM_XHE_ERROR_CONCEALMENT="$xhe_error_concealment" \
  -D DREAM_LIVE_SIGNAL_RATE="$signal_rate" \
  -D DREAM_LIVE_IQ_RING_MS="$iq_ring_ms" \
  -D DREAM_LIVE_PCM_RING_MS="$pcm_ring_ms" \
  -D DREAM_LIVE_SPYSERVER_FREQUENCY="$spyserver_frequency" \
  -D DREAM_FIXED_TIMESYNC=1 \
  -D DREAM_ESP32_DUAL_CORE_AUDIO=1 \
  merge-bin -o merged-flash.bin
