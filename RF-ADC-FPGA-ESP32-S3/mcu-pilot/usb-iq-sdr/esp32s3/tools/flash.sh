#!/bin/sh
set -eu
project=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32s3-usb-iq}"
port="${ESP_PORT:-${1:-}}"
baud="${ESP_BAUD:-460800}"
image="$project/$build_dir/merged-flash.bin"

if [ -z "$port" ]; then
  echo "Set ESP_PORT, for example /dev/cu.usbmodem11401" >&2
  exit 2
fi
if [ ! -f "$image" ]; then
  echo "Missing $image; build the S3 firmware first" >&2
  exit 2
fi
if command -v esptool >/dev/null 2>&1; then
  tool=esptool
elif command -v esptool.py >/dev/null 2>&1; then
  tool=esptool.py
else
  echo "esptool 5.x is required" >&2
  exit 2
fi

echo "Flashing standalone ESP32-S3 USB-IQ bridge to $port"
"$tool" --chip esp32s3 --port "$port" --baud "$baud" \
  --before default-reset --after hard-reset write-flash 0x0 "$image"
