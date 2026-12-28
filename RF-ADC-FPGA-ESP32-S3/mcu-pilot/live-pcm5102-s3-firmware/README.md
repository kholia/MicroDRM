# ESP32-S3 8 MiB live DRM receiver pilot

This is a separate ESP32-S3 target for the fixture-free SpyServer -> 24 ksps
IQ -> DRM -> xHE-AAC -> PCM5102A pipeline. It uses the S3's native Wi-Fi and
does not include ESP-Hosted or any ESP32-P4 assembly.

The initial profile prioritizes a correct, measurable port: Q15 24 ksps input,
ESP-DSP where its portable API selects an S3 kernel, scalar Viterbi, dual-core
xHE-AAC with its decoder-only worker stack in PSRAM, a 1.5 s IQ ring, and a
1.5 s PCM ring. The UART resource line reports
current/minimum/largest PSRAM and both queue occupancies so these rings can be
tuned from evidence.

Build and flash from the repository root:

```sh
make build-live-pcm5102-s3
make verify-live-pcm5102-s3
make flash-live-pcm5102-s3 ESP_PORT=/dev/cu.usbmodem101
make monitor ESP_PORT=/dev/cu.usbmodem101
```

The build produces `build/esp32s3-live-pcm5102-8m/merged-flash.bin`. The flash
target writes that merged image at offset zero. Frequency and bounded-buffer
knobs remain Make variables:

```sh
make build-live-pcm5102-s3 \
  LIVE_SPYSERVER_FREQUENCY=1278000 \
  LIVE_S3_IQ_RING_MS=1500 LIVE_S3_PCM_RING_MS=1500
```

The firmware is deliberately independent of the prerecorded IQ fixture. Its
runtime path is native Wi-Fi -> SpyServer at 192.168.1.53:5555 -> server-side
/8 decimation to 24 ksps -> Q15 offset mixer/time sync/OFDM -> scalar FEC ->
xHE-AAC on core 1 -> a bounded PCM ring -> I2S/PCM5102A. The S3 AES3 Q15 FFT
is selected explicitly and compared with ESP-DSP's ANSI result at startup; a
failed qualification disables the fixed OFDM path instead of trusting bad
SIMD output.

## 8 MiB memory budget

The reduced DRM xHE profile requests about 3,817,699 bytes and reproduces
the complete 888.021-second reference PCM hash `9d18ac2f55b00f03`. Of that,
the large decoder allocations use PSRAM while small hot input/output blocks
prefer internal RAM. The conservative S3 PSRAM commitments are:

| Allocation | Bytes |
|---|---:|
| xHE working set | 3,817,699 |
| 1.5 s 24-ksps stereo-IQ ring | 144,000 |
| 1.5 s 48-kHz stereo-PCM ring | 288,000 |
| core-1 xHE task stack | 114,688 |
| Lazy Journaline cache cap | 262,144 |
| Conservative subtotal | 4,626,531 |
| Nominal remainder in 8 MiB | 3,762,077 |

That remainder must cover Dream's dynamically sized receiver objects,
temporary vectors, Wi-Fi allocations which spill to PSRAM, and fragmentation.
Consequently the image is build-validated but the 8 MiB runtime fit is not
declared proven until a physical N8R8 board reaches audio while its periodic
`resources` line retains useful `psram-min-free` and `psram-largest` margins.
Allocation failures report both internal RAM and PSRAM rather than silently
falling back.

Reproduce the codec memory and full-stream PCM gate on the host with:

```sh
cmake -S mcu-pilot -B /tmp/dream-s3-xaac \
  -DDREAM_XHE_MAX_CHANNELS=1 \
  -DDREAM_XHE_COMPILED_CHANNELS=2 \
  -DDREAM_XHE_COMPILED_ELEMENTS=2 \
  -DDREAM_XHE_NO_MPS=ON -DDREAM_XHE_NO_MPEGD_DRC=ON
cmake --build /tmp/dream-s3-xaac -j
ctest --test-dir /tmp/dream-s3-xaac --output-on-failure
```

Current link figures with ESP-IDF 6.1 and ESP-DSP 1.8.2 are a 3,515,424-byte
application binary and 223,017 bytes of unused static DIRAM. Run `idf.py size`
against the build for the exact figure after each toolchain update; the Make
verifier also rejects the P4 assembly backend or an accidental internal
112 KiB audio stack.

Default PCM5102A pins are BCK=GPIO16, LRCK=GPIO17, DIN=GPIO18, with no MCLK.
Change them in `sdkconfig.defaults` for the actual board. The supplied memory
configuration targets an ESP32-S3 N8R8-style module with 8 MiB octal PSRAM;
quad-PSRAM boards need corresponding ESP-IDF PSRAM settings.
