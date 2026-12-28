#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-live-pcm5102-8m}"
port="${ESP_PORT:?set ESP_PORT to the ESP32-S3 serial port}"
baud="${ESP_BAUD:-460800}"

cd "$repo_root/mcu-pilot/live-pcm5102-s3-firmware"
python3 -m esptool --chip esp32s3 -p "$port" -b "$baud" \
  --before default-reset --after hard-reset write-flash \
  --flash-mode dio --flash-size 8MB --flash-freq 80m \
  0x0 "$build_dir/merged-flash.bin"
