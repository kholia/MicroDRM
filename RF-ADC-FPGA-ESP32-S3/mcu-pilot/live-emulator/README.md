# Isolated live P4 + C6 emulator pilot

This is a second ESP-IDF application. It does not change or link the passing
fixture firmware in `mcu-pilot/`. Two `esp-emu` processes model the production
topology: an ESP32-C6 network adapter supplies Wi-Fi to an ESP32-P4 over the
ESP-Hosted SDIO bridge.

The P4 firmware connects to the Ethernet SpyServer at `192.168.1.53:5555`, sends the native
SpyServer 2.0 handshake/settings, tunes to 778 kHz, requests signed 16-bit IQ at
192 ksample/s, and requires two seconds of non-zero live samples. Port 555 was
explicitly probed and refused; 5555 is the confirmed service port.

## Build and run

The build uses `espressif/idf:v6.0`, pins ESP-Hosted source commit
`9f82ca8bcc732e08ec47ad39bb68cb22149fd279`, and keeps every generated file
under this directory's ignored `build/` tree:

It applies one narrow, source-checked patch to ESP-Hosted 2.12.12 so transport
readiness is published before its callback fires. This removes a polling race
seen under emulation without modifying the existing fixture application.

```sh
./mcu-pilot/live-emulator/tools/prepare_hosted_source.sh
./mcu-pilot/live-emulator/tools/build_docker.sh
SKIP_BUILD=1 ./mcu-pilot/live-emulator/tools/run_dual_emulator.sh
```

The C6 invocation deliberately contains:

```text
--net user --wifi-ssid backup --wifi-password mypassword
```

`backup` names the access point simulated by `esp-emu`; it does not expose or
use credentials for a physical AP. User-mode networking NATs the emulated C6's
outbound TCP connection through the host.

## Scope boundary

This directory currently establishes the live networking and IQ-ingress gate.
It does not claim IQ-to-PCM completion yet: the dependency-minimal Dream RF
stack is still a host C++ target and must be moved behind an allocation-bounded
streaming interface before it can be linked here. The existing fixture firmware
already validates the RISC-V xHE-AAC decoder bit-exactly. The next isolated
slice is to bring the portable Dream synchronizer/OFDM/FAC/SDC/MSC components
into this application and connect their xHE access-unit output to that decoder.
