# SpyServer client provenance

This directory is a source snapshot of
[`miweber67/spyserver_client`](https://github.com/miweber67/spyserver_client),
copied on 2026-08-26 from the locally validated checkout at
`da11ec7dc848046accb2f20f9c84eda93c1cc182` plus its local compatibility fixes.

The snapshot includes the command-line client, protocol definitions, TCP
transport, interface implementation, original README, makefile, and the
upstream GPLv3 `LICENSE`. Nested Git metadata and non-code artwork were not
copied.

For this pilot the client requests signed 16-bit complex IQ at 192 ksample/s
and streams it unmodified to Dream. The ESP32-C6 transport will reuse the
protocol and state-machine lessons, but this POSIX host implementation is not
itself claimed to be ESP-IDF-ready.
