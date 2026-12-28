#!/bin/sh
set -eu

live_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
checkout="$live_root/build/esp-hosted-mcu"
revision="${ESP_HOSTED_REVISION:-9f82ca8bcc732e08ec47ad39bb68cb22149fd279}"

if [ ! -d "$checkout/.git" ]; then
  mkdir -p "$live_root/build"
  git clone https://github.com/espressif/esp-hosted-mcu.git "$checkout"
fi

git -C "$checkout" fetch --depth 1 origin "$revision"
git -C "$checkout" checkout --detach "$revision"
printf '%s\n' "ESP-Hosted source ready at $checkout ($revision)"

