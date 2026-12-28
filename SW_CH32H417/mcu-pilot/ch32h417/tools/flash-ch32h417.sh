#!/usr/bin/env bash
set -euo pipefail

usage() {
    printf 'Usage: %s [--build-only] [--778khz] [--dac]\n' "${0##*/}"
    printf 'Build and flash the centered 1 MHz DRM receiver by default.\n'
    printf 'Use --dac for PCM5102 on PA4 (LRCK), PC10 (BCK) and PB2 (DIN).\n'
}

target=flash-ch32h417
rf_mode=centered
rf_hz=1000000
split_ddc=0
dac=0
for arg in "$@"; do
    case "$arg" in
        --build-only) target=build-ch32h417 ;;
        --dac) dac=1 ;;
        --778khz)
            rf_mode=usb
            rf_hz=778000
            split_ddc=1
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            exit 2
            ;;
    esac
done

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
audio_args=("PCM_OUTPUT=${PCM_OUTPUT:-0}" "USB_AUDIO=${USB_AUDIO:-1}")
profile_suffix=
probe_speed=medium
if (( dac )); then
    adc_rate=${CENTERED_ADC_RATE:-444444}
    audio_args=(PCM_OUTPUT=1 USB_AUDIO=0 "PCM_I2S=${PCM_I2S:-3}"
                XHE_PCM_RATE=48000 "CENTERED_ADC_RATE=$adc_rate"
                CHANNEL_OPTIMIZATIONS=1 PILOT_GRID_ROTATION=1 SLIDING_MODE_SCORE=1)
    profile_suffix="-dac-i2s${PCM_I2S:-3}"
    if [[ $rf_mode == centered && ( $adc_rate == 444444 || $adc_rate == 800000 ) ]]; then
        audio_args+=(V5F_CODEC_ITCM=1
                     "FFMPEG_CH32_EXTRA_CFLAGS=-DFFMPEG_MCU_ITCM_USAC=1 ${FFMPEG_CH32_EXTRA_CFLAGS:-}")
        if [[ $adc_rate == 800000 ]]; then
            audio_args+=(LIVE_RF_CIC_DECIMATION=16)
        fi
        profile_suffix+=-$adc_rate-itcm
    fi
    probe_speed=low
fi
build_dir=${CH32_BUILD_DIR:-${TMPDIR:-/tmp}/dream-ch32h417-$rf_mode-$rf_hz-$UID$profile_suffix}

exec make -C "$repo_root" -j"${JOBS:-4}" "$target" \
    RF_INPUT_MODE="$rf_mode" RF_TUNE_HZ="$rf_hz" V3F_DDC="$split_ddc" \
    "${audio_args[@]}" MSC_ITERATIONS=1 \
    "CH32_BUILD_DIR=$build_dir" "CH32_WLINK_FLAGS=${CH32_WLINK_FLAGS:---speed $probe_speed}"
