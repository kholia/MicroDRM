# Frozen TinyUSB source

- Repository: `https://github.com/hathach/tinyusb.git`
- Commit: `48ffe1556be15ef190ac429e2a02b2742945868c`
- Commit date: 2026-09-18
- Subject: `Retire target-debugger for agentrc's hw-debugger and hw-validator (#3933)`

The `src/` tree and `LICENSE` are copied verbatim from that commit. The local
`CMakeLists.txt` is project-owned and deliberately compiles only the ESP32-S3
device-side CDC, Audio, core, FIFO, and Synopsys DWC2 sources used by this
firmware. Builds therefore do not float with GitHub master.

To audit the frozen tree:

```sh
git clone https://github.com/hathach/tinyusb.git /tmp/tinyusb-audit
git -C /tmp/tinyusb-audit checkout 48ffe1556be15ef190ac429e2a02b2742945868c
diff -ru /tmp/tinyusb-audit/src \
  mcu-pilot/usb-iq-sdr/esp32s3/components/tinyusb/src
cmp /tmp/tinyusb-audit/LICENSE \
  mcu-pilot/usb-iq-sdr/esp32s3/components/tinyusb/LICENSE
```
