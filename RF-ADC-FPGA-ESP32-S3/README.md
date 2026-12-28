# ESP32-S3 DRM receiver

Build from this directory with Docker and the ESP-IDF 6.1 image. Both
receiver builds target 8 MiB flash and 8 MiB octal PSRAM. Both decode DRM
and xHE-AAC on the S3 and drive a PCM5102A over I²S. The DAC defaults
are BCK=GPIO16, LRCK=GPIO17 and DIN=GPIO18.

## V1 · SpyServer

V1 uses native Wi-Fi to pull IQ from SpyServer at 24 ksps by default.
Create `mcu-pilot/live-pcm5102-s3-firmware/wifi.local.defaults` with
your network and server settings before the first build.

```text
CONFIG_DREAM_WIFI_SSID="your-ssid"
CONFIG_DREAM_WIFI_PASSWORD="your-password"
CONFIG_DREAM_SPYSERVER_HOST="192.168.1.53"
CONFIG_DREAM_SPYSERVER_PORT=5555
```

```sh
make build-v1 LIVE_S3_DEFAULTS='sdkconfig.defaults;wifi.local.defaults'
make flash-v1 ESP_PORT=/dev/ttyACM0
```

Choose the SpyServer center frequency with `LIVE_SPYSERVER_FREQUENCY`.
The imported default tunes 778 kHz and removes a +5 kHz carrier offset
for the 783 kHz service. Use a fresh build directory via
`LIVE_S3_BUILD_DIR` when changing defaults after the initial build, and
pass the same directory to the flash target. See the
[SpyServer receiver notes](mcu-pilot/live-pcm5102-s3-firmware/README.md).

## V2 — MS9280 and AGRV2KQ32

The MS9280 samples RF at 30.72 MS/s. The CPLD mixes around 7.68 MHz and
decimates to 48,000 complex IQ pairs per second. The S3 arms an SPI DMA
descriptor and toggles READY. The CPLD sends 32 signed 16-bit IQ pairs per
transaction. The S3 tracks invalid frames, sequence gaps, ADC overrange,
and blocks discarded when the decoder ring is full.

```sh
make check-spi-link
make -C ms9280-2k-probe supra-q32
make build-v2
make flash-v2 ESP_PORT=/dev/ttyACM0
```

Use the [Q32 wiring and programming guide](ms9280-2k-probe/README.md).
V2 uses SPI mode 0 with reset=GPIO8, READY=GPIO9, CS=GPIO10,
MOSI=GPIO11 and SCK=GPIO12. The default expects a DRM carrier centered
at 7.68 MHz. To adjust the digital offset or gain, supply a further
defaults overlay through `LIVE_S3_SPI_DEFAULTS` and use a fresh
`LIVE_S3_SPI_BUILD_DIR`. The overlay uses
`CONFIG_DREAM_FRONTEND_OFFSET_HZ` and `CONFIG_DREAM_FRONTEND_GAIN_SHIFT`.

## ESP32-P4 · SpyServer

The P4 project receives SpyServer IQ over Wi-Fi through its ESP32-C6
coprocessor and decodes DRM on the P4. Copy the Wi-Fi overlay above to
`mcu-pilot/live-pcm5102-firmware/wifi.local.defaults` with the settings
for that board.

```sh
make build-live-pcm5102 LIVE_P4_DEFAULTS='sdkconfig.defaults;wifi.local.defaults'
make flash-live-pcm5102 ESP_PORT=/dev/ttyACM0
```

The [P4 live receiver notes](mcu-pilot/live-pcm5102-firmware/README.md)
also cover the 24 ksps SIMD build. The
[P4/C6 emulator project](mcu-pilot/live-emulator/README.md) includes its
own SpyServer client and replay tooling.

## Other imported ESP32-S3 projects

The source snapshot comes from `dream-v3` commit `4de8cc9e` and includes
the shared Dream and codec sources, build tools, and replay inputs.

- [Split OFDM S3 receiver](mcu-pilot/split-ofdm-s3/README.md) supports host-assisted TCP and the larger FPGA's SPI carrier stream. Generate the 24 ksps replay fixture with `make fixture-24k`.
- [USB IQ SDR](mcu-pilot/usb-iq-sdr/README.md) exposes the AD9226/Cyclone IV's IQ input as USB audio. It also has a local tone test.
