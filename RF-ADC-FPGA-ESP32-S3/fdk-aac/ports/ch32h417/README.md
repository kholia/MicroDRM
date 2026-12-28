# CH32H417 xHE-AAC decoder port

This port builds the FDK-AAC decoder for the CH32H417 V5F core and a small V3F
boot image. It is intentionally a DRM receiver profile, not a general-purpose
FDK build.

## Memory contract

- one decoder instance
- mono or stereo only (`FDK_AAC_MAX_CHANNELS=2`)
- at most 2048 decoded samples per channel per frame
- tagged FDK scratch buffers with the same lifetime are physically overlaid
- 9 KiB DTCM allocator pool and 190 KiB shared-SRAM allocator pool
- 16 KiB V5F stack

Streams outside that contract are rejected or report an output-buffer error.
The original eight-channel, 4096-sample FDK workspaces are deliberately not
reserved.

The host probe decodes the complete 20,813-frame xHE-AAC fixture in
`mcu-pilot/assets`. Core5 is one 16 KiB stereo frame and is supplied externally;
the production wrapper aliases that storage with its final 16-bit PCM buffer.
The regression allocates the shared block from the fixed arena and reaches a
194,208-byte peak (8,872 fast and 185,336 bulk) inside the 203,776-byte arena
with no failed allocations. It also verifies that
a three-layer `TT_DRM` decoder opens and that closing the decoder frees every
arena allocation. The generic host-optimized build's PCM hash
(`0a502e516bdf4826`) matches the eight-channel, 4096-sample, non-overlay build.
The V5F profile's forced-portable arithmetic has its own checked fingerprint,
`ea672b8f0a83bcbc`; `mcu-pilot/ch32h417` makes that full-stream test mandatory
in `make verify`. The 9,568-byte total margin is a measured floor; validate a
representative corpus of real DRM type-9 configurations before freezing a
production memory map. The DRM/raw transport FIFO is bounded at 4 KiB and the
PCM limiter is dimensioned for the actual stereo/48 kHz contract; together
these remove 71,872 bytes from the old FDK peak without changing the checked
PCM stream.

## Build

Use the WCH RISC-V GCC toolchain, or override `CROSS_COMPILE` with a compatible
RV32 bare-metal toolchain:

```sh
make CROSS_COMPILE=/path/to/riscv-none-elf-
```

The output is `build/ch32h417-fdk-aac.bin`. It contains the V3F image padded to
offset `0x10000`, followed by the V5F decoder image.

Run the bounded-memory regression on the host with:

```sh
make host-probe
```

## Hardware status

The code is cross-compiled and host-stream tested, but has not yet been run on
a CH32H417 board. Board validation must cover allocator telemetry over UART,
stack watermarking, real DRM type-9 configurations, cycle counts, and PCM
output checks before reducing either the arena or stack further.
