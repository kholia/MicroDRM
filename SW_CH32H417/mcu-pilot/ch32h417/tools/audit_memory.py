#!/usr/bin/env python3
"""Check the CH32H417 V5F firmware's code and DMA memory placement."""

import argparse
from collections import defaultdict
import os
import re
import subprocess
from typing import NamedTuple


# V5F flash partition and usable RAM windows for the receiver board.
# Shared SRAM excludes the V3F launch code, data and stack.
FLASH = (0x00010000, 0x000F0000)
ITCM = (0x200A0000, 0x200C0000)
DTCM = (0x200C0400, 0x200FFE00)
SHARED = (0x20111000, 0x2017F800)
CODEC_FUNCTIONS = (
    "sbr_qmf_analysis_16",
    "sbr_qmf_synthesis_mono",
    "sbr_hf_assemble",
    "synthesize_acelp",
    "ff_tx_mdct_inv_float_c",
    "ff_tx_fft64_ns_float_c",
)
SECTION_LINE = re.compile(
    r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)"
    r"\s+[0-9a-f]+\s+\S+\s+(.*)$", re.MULTILINE
)
SYMBOL_LINE = re.compile(
    r"^([0-9a-f]+) (.{7}) (\S+)\s+([0-9a-f]+) (?:\.hidden )?(.+)$",
    re.MULTILINE,
)


class Section(NamedTuple):
    size: int
    vma: int
    lma: int
    flags: set


class Symbol(NamedTuple):
    address: int
    kind: str
    section: str
    size: int


def read_layout(objdump, elf):
    output = subprocess.check_output(
        [objdump, "-w", "-h", "-t", "-C", elf],
        text=True,
        env={**os.environ, "LC_ALL": "C"},
    )
    headers, _, table = output.partition("SYMBOL TABLE:")
    sections = {}
    for name, size, vma, lma, flags in SECTION_LINE.findall(headers):
        sections[name] = Section(
            int(size, 16), int(vma, 16), int(lma, 16), set(flags.split(", "))
        )
    symbols = defaultdict(list)
    for address, flags, section, size, name in SYMBOL_LINE.findall(table):
        symbols[name].append(Symbol(int(address, 16), flags[-1], section, int(size, 16)))
    return sections, symbols


def in_range(address, size, bounds):
    start, end = bounds
    return size > 0 and start <= address and address + size <= end


def check_section(sections, name, region, bounds, flags):
    section = sections.get(name)
    if section is None:
        raise ValueError(f"missing section {name}")
    if not flags <= section.flags:
        raise ValueError(f"{name} lacks required section flags {sorted(flags - section.flags)}")
    if not in_range(section.vma, section.size, bounds):
        raise ValueError(f"{name} at 0x{section.vma:08x} ({section.size} bytes) exceeds {region}")
    return section


def get_symbol(symbols, name):
    entries = symbols.get(name, ())
    if len(entries) != 1:
        raise ValueError(f"expected one symbol {name}, found {len(entries)}")
    return entries[0]


def check_symbol(sections, symbols, name, section, kind):
    symbol = get_symbol(symbols, name)
    if symbol.section != section or symbol.kind != kind:
        raise ValueError(
            f"{name} is in {symbol.section} at 0x{symbol.address:08x}; expected {section}"
        )
    area = sections[section]
    if not in_range(symbol.address, symbol.size, (area.vma, area.vma + area.size)):
        raise ValueError(f"{name} has an empty or out-of-bounds extent in {section}")
    if kind == "O" and symbol.address % 32:
        raise ValueError(f"{name} is not 32-byte aligned")
    return symbol.size


def audit(args):
    sections, symbols = read_layout(args.objdump, args.elf)
    code = check_section(sections, ".load", "ITCM", ITCM, {"ALLOC", "CODE", "LOAD", "CONTENTS"})
    if not in_range(code.lma, code.size, FLASH):
        raise ValueError(f".load flash source 0x{code.lma:08x} ({code.size} bytes) exceeds V5F flash")
    for name, expected in (
        ("_loadcode_lma", code.lma),
        ("_loadcode_vma_start", code.vma),
        ("_loadcode_vma_end", code.vma + code.size),
        ("_load_base", code.vma),
    ):
        actual = get_symbol(symbols, name).address
        if actual != expected:
            raise ValueError(f"{name} is 0x{actual:08x}; expected 0x{expected:08x}")

    functions = list(CODEC_FUNCTIONS) if args.codec_itcm else []
    if args.rf_ddc_itcm:
        functions.append("dream_ch32_rf_ddc_process")
    if args.usac_itcm:
        functions.append("ff_aac_usac_decode_frame")
    if args.usb_itcm:
        functions.append("dream_ch32_live_usb_in_complete")
    for name in functions:
        check_symbol(sections, symbols, name, ".load", "F")

    namespace = "(anonymous namespace)::"
    dma = check_section(sections, ".dma_buffers", "shared SRAM", SHARED, {"ALLOC"})
    for name in ("adc_raw", "iq_pairs", "pcm_samples"):
        check_symbol(sections, symbols, namespace + name, ".dma_buffers", "O")

    print(f"Memory audit: {code.size} bytes of flash-backed ITCM code, "
          f"{len(functions)} hot functions checked")
    print(f"Memory audit: {dma.size} bytes reserved for DMA in shared SRAM")
    if args.dac_reserve:
        fast_bank, fast_range, fast_section = (
            ("DTCM", DTCM, ".ffmpeg_audio_workspace_dtcm") if args.codec_itcm
            else ("ITCM", ITCM, ".bss")
        )
        check_section(sections, fast_section, fast_bank, fast_range, {"ALLOC"})
        check_section(sections, ".audio_workspace", "shared SRAM", SHARED, {"ALLOC"})
        fast = check_symbol(sections, symbols, namespace + "dac_pending_fast", fast_section, "O")
        tail = check_symbol(sections, symbols, namespace + "dac_pending_tail", ".audio_workspace", "O")
        # Each queued mono frame occupies one 16-bit sample.
        expected_fast = (6144 if args.codec_itcm else 4096) * 2
        expected_tail = 3072 * 2
        if (fast, tail) != (expected_fast, expected_tail):
            raise ValueError(
                f"DAC reserve has {fast}/{tail} bytes in its two banks; "
                f"expected {expected_fast}/{expected_tail}"
            )
        print(f"Memory audit: DAC reserve {fast} bytes in {fast_bank}, {tail} bytes in shared SRAM")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--objdump", required=True, help="RISC-V GNU objdump")
    parser.add_argument("--rf-ddc-itcm", action="store_true", help="require V5F RF DDC in ITCM")
    parser.add_argument("--codec-itcm", action="store_true", help="require codec kernels in ITCM")
    parser.add_argument("--usac-itcm", action="store_true", help="require the USAC decoder entry in ITCM")
    parser.add_argument("--usb-itcm", action="store_true", help="require the USB IN handler in ITCM")
    parser.add_argument("--dac-reserve", action="store_true", help="check the asynchronous DAC queue")
    parser.add_argument("elf")
    try:
        audit(parser.parse_args())
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Memory audit failed: {exc}\n")


if __name__ == "__main__":
    main()
