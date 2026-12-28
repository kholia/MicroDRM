# Dream Baby SDR native SDR++ source

This module makes the FPGA + ESP32-S3 receiver behave like one conventional
tunable SDR inside SDR++. It deliberately does **not** impersonate Airspy's
USB VID/PID or proprietary device identity. It provides the behavior we need:

- `Dream Baby SDR` appears in SDR++'s Source list.
- The source opens the existing 48-ksps, stereo UAC2 IQ interface.
- SDR++'s hardware `tuneHandler()` sends `FREQ <Hz>` over the composite CDC
  interface, which the S3 forwards to the FPGA NCO.
- With the panorama FPGA image, SDR++ uses ordinary Normal tuning: the FPGA
  remains centered while a software VFO can move anywhere in the useful span.
- A background control worker continuously drains CDC telemetry, reconnects
  after USB re-enumeration, and resends the most recent frequency.

The legacy `Audio` source plus `sdrpp_tune_bridge.py` remains available as a
diagnostic path, but it must not run at the same time as this module because
both would compete for the CDC device.

## Build and verify

Build the matching SDR++ checkout first. The default paths assume the current
macOS development layout:

```sh
make build-usb-iq-sdr-sdrpp-source
make verify-usb-iq-sdr-sdrpp-source
```

Override `SDRPP_SOURCE_DIR` or `SDRPP_BUILD_DIR` if needed. The verification
includes a pseudo-terminal CDC transaction and a headless SDR++ server module-
load test.

### Linux build and local install

On Linux, first build the same SDR++ checkout used by the installed/running
SDR++ binary. Then close SDR++ and run:

```sh
./mcu-pilot/usb-iq-sdr/sdrpp-source/tools/install_linux.sh \
    --sdrpp-source "$HOME/repos/SDRPlusPlus" \
    --sdrpp-build "$HOME/repos/SDRPlusPlus/build"
```

The script checks the toolchain and `rtaudio`, `volk`, and `fftw3f`
development packages; performs a Release build, CDC unit test, and SDR++
module-load smoke test; installs
`~/.local/lib/sdrpp/plugins/dream_baby_sdr_source.so`; and safely registers
that absolute path in `~/.config/sdrpp/config.json`. It makes a timestamped
configuration backup and does not require `sudo`. SDR++ must have been run
once so that its config file exists.

Useful overrides are:

```sh
# A non-default SDR++ configuration root
./mcu-pilot/usb-iq-sdr/sdrpp-source/tools/install_linux.sh \
    --config "$HOME/.config/sdrpp/config.json"

# Build and install the .so, but leave SDR++ configuration untouched
./mcu-pilot/usb-iq-sdr/sdrpp-source/tools/install_linux.sh --no-register

# See every path, test, and install option
./mcu-pilot/usb-iq-sdr/sdrpp-source/tools/install_linux.sh --help
```

Do not compile against arbitrary newer headers than the SDR++ executable: its
external-module ABI is tied to the matching source/build tree.

## Register with SDR++

Close SDR++, then run:

```sh
make install-usb-iq-sdr-sdrpp-source
```

The installer preserves the existing configuration, writes a timestamped
backup, registers the module by its absolute build path, selects it, enables
Normal tuning, and initializes the hardware center to 789 kHz. It does not write into
`/usr/local` and does not need `sudo`.

Start the matching SDR++ build through the documented launcher:

```sh
make run-usb-iq-sdr-sdrpp
```

Using the matching executable and headers avoids plugin ABI skew. Override
`SDRPP_BIN` only when another SDR++ executable is known to match that build.

Choose `Dream Baby SDR` under Source and press Play. With the panorama FPGA
image, the 789-kHz hardware center shows 778--800 kHz simultaneously. Clicking
a station inside that range moves SDR++'s software VFO without needlessly
retuning the FPGA; dragging past the capture edge retunes it automatically.
This is the same center/VFO model used by conventional SDR sources. Do not run
the old Rigctl tune bridge and do not select the generic Audio source.

The source panel shows the selected UAC device, CDC connection, requested
frequency, command/acknowledgement counts, and audio-input overflow count.
The default CDC discovery patterns are `/dev/cu.usbmodemDREAMIQCDC*` on macOS
and `/dev/ttyACM*` on Linux. An explicit path can be stored as `cdcPath` in
`dream_baby_sdr_source_config.json` when multiple devices are connected.

To unregister the module while preserving everything else:

```sh
make uninstall-usb-iq-sdr-sdrpp-source
```
