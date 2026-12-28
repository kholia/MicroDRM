#!/usr/bin/env python3
"""Read CH32H417 core registers through WCH-Link, then resume both cores.

Uses libusb via ctypes; no PyUSB dependency. Transport and abstract register
access follow https://github.com/ch32-rs/wlink/blob/main/protocol.md and
https://github.com/ch32-rs/wlink/blob/main/src/dmi.rs . Unlike wlink's default
register command, this selects each hart explicitly (V3F=0, V5F=1).
Debug attachment interrupts RF capture; reset the receiver after inspection.
"""
import argparse
import ctypes as c
import json
import time
from pathlib import Path


class Probe:
    def __init__(self):
        self.usb = c.CDLL("libusb-1.0.so.0")
        self.usb.libusb_init.argtypes = [c.c_void_p]
        self.usb.libusb_open_device_with_vid_pid.argtypes = [c.c_void_p, c.c_uint16, c.c_uint16]
        self.usb.libusb_open_device_with_vid_pid.restype = c.c_void_p
        self.usb.libusb_claim_interface.argtypes = [c.c_void_p, c.c_int]
        self.usb.libusb_release_interface.argtypes = [c.c_void_p, c.c_int]
        self.usb.libusb_close.argtypes = [c.c_void_p]
        self.usb.libusb_bulk_transfer.argtypes = [c.c_void_p, c.c_ubyte,
            c.c_void_p, c.c_int, c.POINTER(c.c_int), c.c_uint]
        if self.usb.libusb_init(None):
            raise RuntimeError("libusb initialization failed")
        self.handle = self.usb.libusb_open_device_with_vid_pid(None, 0x1a86, 0x8010)
        if not self.handle:
            raise RuntimeError("WCH-Link not found or inaccessible")
        result = self.usb.libusb_claim_interface(self.handle, 0)
        if result:
            self.usb.libusb_close(self.handle)
            raise RuntimeError(f"claim interface failed: {result}")

    def command(self, command, payload):
        packet = bytes([0x81, command, len(payload)]) + payload
        out = c.create_string_buffer(packet)
        count = c.c_int()
        result = self.usb.libusb_bulk_transfer(self.handle, 0x01, out, len(packet), c.byref(count), 1000)
        if result or count.value != len(packet):
            raise RuntimeError(f"USB write failed: {result}/{count.value}")
        incoming = c.create_string_buffer(64)
        result = self.usb.libusb_bulk_transfer(self.handle, 0x81, incoming, 64, c.byref(count), 1000)
        if result:
            raise RuntimeError(f"USB read failed: {result}")
        response = incoming.raw[:count.value]
        if len(response) < 3 or response[:2] != bytes([0x82, command]):
            raise RuntimeError(f"probe response: {response.hex()}")
        return response[3:]

    def dmi(self, address, value=0, write=False):
        payload = bytes([address]) + value.to_bytes(4, "big") + bytes([2 if write else 1])
        for _ in range(50):
            response = self.command(0x08, payload)
            if len(response) != 6:
                raise RuntimeError(f"DMI response: {response.hex()}")
            if response[-1] == 0:
                return int.from_bytes(response[1:5], "big")
            if response[-1] != 3:
                raise RuntimeError(f"DMI error: {response.hex()}")
            time.sleep(.005)
        raise RuntimeError("DMI remained busy")

    def register(self, number):
        self.dmi(0x16, 7 << 8, True)
        self.dmi(0x17, 0x00220000 | number, True)
        status = self.dmi(0x16)
        if status & (0x17 << 8):
            raise RuntimeError(f"abstract register read status={status:08x}")
        return self.dmi(0x04)

    def close(self):
        self.usb.libusb_release_interface(self.handle, 0)
        self.usb.libusb_close(self.handle)

    def write_register(self, number, value):
        self.dmi(0x16, 7 << 8, True)
        self.dmi(0x04, value, True)
        self.dmi(0x17, 0x00230000 | number, True)
        status = self.dmi(0x16)
        if status & (0x17 << 8):
            raise RuntimeError(f"abstract register write status={status:08x}")

    def memory(self, address, words):
        saved = [self.register(0x1005), self.register(0x1006)]
        values = []
        try:
            self.dmi(0x20, 0x0002a303, True)  # load word through x5 into x6
            self.dmi(0x21, 0x00100073, True)  # return to debugger
            for offset in range(words):
                self.dmi(0x16, 7 << 8, True)
                self.dmi(0x04, address + 4 * offset, True)
                self.dmi(0x17, 0x00271005, True)
                status = self.dmi(0x16)
                if status & (0x17 << 8):
                    raise RuntimeError(f"memory read status={status:08x}")
                values.append(self.register(0x1006))
        finally:
            for number, value in zip((0x1005, 0x1006), saved):
                self.write_register(number, value)
        return values

    def heap(self, start, end):
        """Read the RV32 allocator headers, stopping before an invalid link."""
        blocks = []
        address, previous = start, 0
        for _ in range((end - start) // 16):
            if address % 16 or not start <= address <= end - 16:
                return {"blocks": blocks, "error": f"invalid header {address:08x}"}
            size_flags, prev, following, site = self.memory(address, 4)
            size = size_flags & ~1
            block = {"address": f"0x{address:08x}", "bytes": size,
                     "used": bool(size_flags & 1), "previous": f"0x{prev:08x}",
                     "next": f"0x{following:08x}", "site_phase": f"0x{site:08x}"}
            blocks.append(block)
            expected = address + 16 + size
            if (prev != previous or size < 16 or size % 16 or expected > end or
                following != (0 if expected == end else expected)):
                block["nearby"] = self.memory(max(start, address - 64),
                    min(64, (end - max(start, address - 64)) // 4))
                return {"blocks": blocks, "error": "damaged header"}
            if not following:
                return {"blocks": blocks}
            previous, address = address, following
        return {"blocks": blocks, "error": "header walk limit"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--read-address", type=lambda value: int(value, 0))
    parser.add_argument("--words", type=int, default=24)
    parser.add_argument("--stack-words", type=int, default=0)
    parser.add_argument("--delay-seconds", type=float, default=0)
    parser.add_argument("--heap", nargs=2, type=lambda value: int(value, 0),
                        metavar=("START", "END"), help="inspect RV32 heap headers")
    args = parser.parse_args()
    if not 0 <= args.delay_seconds <= 30 or not 0 <= args.stack_words <= 6144:
        parser.error("delay must be 0..30 seconds and stack words 0..6144")
    if args.heap and not (0x20000000 <= args.heap[0] < args.heap[1] <= 0x20200000):
        parser.error("heap must be within the receiver's SRAM address range")
    time.sleep(args.delay_seconds)
    probe = Probe()
    result = {}
    halted = []
    try:
        result["probe"] = probe.command(0x0d, b"\x01").hex()
        result["chip"] = probe.command(0x0d, b"\x02").hex()
        for hart in (0, 1):
            select = 1 | (hart << 16)
            probe.dmi(0x10, select | (1 << 31), True)
            halted.append(hart)
            status = probe.dmi(0x11)
            record = {"dmstatus": f"0x{status:08x}"}
            result[f"hart{hart}"] = record
            if status & ((1 << 14) | (1 << 12)):
                continue
            for name, number in (("dpc", 0x7b1), ("mepc", 0x341),
                ("mcause", 0x342), ("mtval", 0x343), ("ra", 0x1001),
                ("sp", 0x1002), ("misa", 0x301), ("marchid", 0xf12)):
                try:
                    record[name] = f"0x{probe.register(number):08x}"
                except RuntimeError as error:
                    record[name] = str(error)
            if hart == 1 and args.read_address is not None:
                record["memory_address"] = f"0x{args.read_address:08x}"
                record["memory"] = probe.memory(args.read_address, args.words)
            if hart == 1:
                record["gprs"] = {
                    f"x{index}": f"0x{probe.register(0x1000 + index):08x}"
                    for index in range(1, 32)
                }
            if hart == 1 and args.stack_words:
                stack = int(record["sp"], 0)
                if not 0x200a0000 <= stack < 0x200c0000:
                    raise RuntimeError(f"unexpected V5F stack pointer: {stack:08x}")
                # Never read past the top of the V5F SRAM stack. A complete
                # active stack permits offline DWARF unwinding with GDB.
                record["stack"] = probe.memory(stack, min(
                    args.stack_words, (0x200c0000 - stack) // 4))
            if hart == 1 and args.heap:
                record["heap"] = probe.heap(*args.heap)
    finally:
        for hart in halted:
            try:
                probe.dmi(0x10, 1 | (hart << 16) | (1 << 30), True)
            except RuntimeError as error:
                result[f"resume_hart{hart}"] = str(error)
        try:
            probe.command(0x0d, b"\xff")
        finally:
            probe.close()
        args.output.write_text(json.dumps(result, indent=2) + "\n")
        display = dict(result)
        if args.heap:
            display["hart1"] = dict(result["hart1"])
            heap = result["hart1"].get("heap", {})
            display["hart1"]["heap"] = {"blocks": len(heap.get("blocks", [])),
                "error": heap.get("error"), "last": heap.get("blocks", [])[-1:]}
        print(json.dumps(display, indent=2), flush=True)


if __name__ == "__main__":
    main()
