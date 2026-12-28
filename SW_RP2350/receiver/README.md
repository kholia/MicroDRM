# RP2350 receiver source

The receiver is a bare-metal Rust application for Fruit Jam, Core2350B2 and RP2350-PiZero. Run the [RP2350 build and bench commands](../README.md) from the MicroDRM repository root.

The upstream DecDRM pin is CasualArclamp's `7ab4895f4c757bb70038442fce96e737a7963111`. `build.py --stage-only` extracts its decoder source and applies `decdrm-embedded.patch` in the build directory. The patch carries the existing single-precision embedded DecDRM port from Lionel's firmware revision `0b874b05677b75c3f69d23a714e72571ef2ef071`. The embedded core retains the upstream GPL-2.0-or-later terms.

Adapted hardware and audio code from Lionel retains its MIT notice in [LICENSE-MIT](LICENSE-MIT). The combined receiver is distributed under the GPL-3.0-or-later terms in [LICENSE](LICENSE). FFmpeg and FDK AAC retain their own notices.
