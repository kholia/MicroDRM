#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
build_dir="${ESP_IDF_BUILD_DIR:-build/esp32p4-live-pcm5102}"
build_path="$repo_root/mcu-pilot/live-pcm5102-firmware/$build_dir"
port="${ESP_PORT:-${1:-}}"
baud="${ESP_BAUD:-921600}"

if [ -z "$port" ]; then
  echo "usage: ESP_PORT=/dev/cu.usbmodemXXXX $0" >&2
  exit 2
fi

bootloader="$build_path/bootloader/bootloader.bin"
partition_table="$build_path/partition_table/partition-table.bin"
application="$build_path/dream_live_pcm5102.bin"
sdkconfig="$build_path/sdkconfig"
for image in "$bootloader" "$partition_table" "$application" "$sdkconfig"; do
  if [ ! -f "$image" ]; then
    echo "live firmware image is missing: $image" >&2
    exit 1
  fi
done

for required in \
  CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y \
  CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y \
  CONFIG_ESP_WIFI_REMOTE_LIBRARY_HOSTED=y \
  CONFIG_ESP_HOSTED_P4_DEV_BOARD_FUNC_BOARD=y \
  CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO=y \
  CONFIG_DREAM_PCM5102_BCLK_GPIO=51 \
  CONFIG_DREAM_PCM5102_WS_GPIO=31 \
  CONFIG_DREAM_PCM5102_DOUT_GPIO=30; do
  if ! grep -Fxq "$required" "$sdkconfig"; then
    echo "refusing to flash: missing '$required' in $sdkconfig" >&2
    exit 1
  fi
done

if command -v esptool >/dev/null 2>&1; then
  esptool_command=esptool
else
  esptool_command=esptool.py
fi

echo "Flashing fixture-free live P4 firmware on $port at $baud baud"
"$esptool_command" --chip esp32p4 --port "$port" --baud "$baud" \
  --before default-reset --after hard-reset write-flash \
  --flash-mode dio --flash-freq 80m --flash-size 8MB \
  0x2000 "$bootloader" \
  0x8000 "$partition_table" \
  0x10000 "$application"
