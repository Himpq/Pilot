#!/usr/bin/env python3
"""Verify the A7 C II 2.01 libWlanResource.so facts used by pilot_wifi.h.

This is an offline evidence check: it validates the ELF identity, exported
symbol addresses and the exact entry words / b.ne target that the hardware
adapter checks at runtime.  It needs no camera and no IDA licence.

Usage:
    python3 modules/sdb/a7c2/verify_libwlanresource.py path/to/libWlanResource.so

The target firmware's `/lib/libWlanResource.so` is not redistributed with
Pilot; extract it from your own A7 C II 2.01 firmware image and pass its path.
"""
from __future__ import annotations

import hashlib
import struct
import sys
from pathlib import Path

EXPECTED_SIZE = 43864
EXPECTED_SHA256 = "aff1a6cdd736e65f8557372376d425c6e95266f7bedf97c9b24331f4212a9e1c"

# Symbol -> (ELF virtual address, expected size from IDA / dynsym).
EXPECTED_SYMBOLS = {
    "wlanResource_init": (0x003D20, 388),
    "wlanResource_res": (0x003EA4, 168),
    "wlanResource_sus": (0x004320, 460),
    "_Z9startWlanbhh": (0x005C4C, 616),
    "_Z8stopWlanb": (0x006018, 420),
}

# ELF virtual addresses equal file offsets in the first PT_LOAD (vaddr 0).
EXPECTED_ENTRY_WORDS = {
    "wlanResource_res": (0x003EA4, [0x7100201F, 0x54000481, 0xA9BE7BFD]),
    "wlanResource_sus": (0x004320, [0xA9BC7BFD, 0x910003FD, 0xA90153F3]),
    "_Z9startWlanbhh": (0x005C4C, [0xA9BB7BFD, 0x910003FD, 0xA9025BF5, 0x53001C16]),
}


def u16(data: bytes, off: int) -> int:
    return struct.unpack_from("<H", data, off)[0]


def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def u64(data: bytes, off: int) -> int:
    return struct.unpack_from("<Q", data, off)[0]


def dynamic_symbols(data: bytes) -> dict[str, tuple[int, int]]:
    """Return {name: (st_value, st_size)} from .dynsym/.dynstr."""
    shoff = u64(data, 0x28)
    shentsize = u16(data, 0x3A)
    shnum = u16(data, 0x3C)
    sections = []
    for index in range(shnum):
        off = shoff + index * shentsize
        name, kind, _flags, addr, file_off, size, link, _info, _align, entsize = struct.unpack_from(
            "<IIQQQQIIQQ", data, off
        )
        sections.append((name, kind, addr, file_off, size, link, entsize))

    shstr = sections[u16(data, 0x3E)]
    strtab_off, strtab_size = shstr[3], shstr[4]
    shstrtab = data[strtab_off : strtab_off + strtab_size]

    def cstr(blob: bytes, offset: int) -> str:
        end = blob.find(b"\0", offset)
        if end < 0:
            end = len(blob)
        return blob[offset:end].decode("utf-8", errors="replace")

    out: dict[str, tuple[int, int]] = {}
    for name_off, kind, _addr, file_off, size, link, entsize in sections:
        if cstr(shstrtab, name_off) != ".dynsym":
            continue
        strsec = sections[link]
        dynstr = data[strsec[3] : strsec[3] + strsec[4]]
        step = entsize or 24
        for off in range(file_off, file_off + size, step):
            st_name, _info, _other, _shndx, st_value, st_size = struct.unpack_from("<IBBHQQ", data, off)
            if st_name:
                out[cstr(dynstr, st_name)] = (st_value, st_size)
    return out


def branch_target(pc: int, word: int) -> int:
    imm = (word >> 5) & 0x7FFFF
    if imm & 0x40000:
        imm -= 0x80000
    return pc + (imm << 2)


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: verify_libwlanresource.py path/to/libWlanResource.so", file=sys.stderr)
        return 2
    path = Path(sys.argv[1])
    try:
        data = path.read_bytes()
    except OSError as exc:
        print(f"cannot read {path}: {exc}", file=sys.stderr)
        return 1

    errors: list[str] = []
    actual_sha = hashlib.sha256(data).hexdigest()
    print(f"file:   {path}")
    print(f"size:   {len(data)} bytes")
    print(f"sha256: {actual_sha}")
    if len(data) != EXPECTED_SIZE:
        errors.append(f"size {len(data)} != {EXPECTED_SIZE}")
    if actual_sha != EXPECTED_SHA256:
        errors.append(f"sha256 {actual_sha} != {EXPECTED_SHA256}")
    if data[:4] != b"\x7fELF":
        errors.append("not an ELF file")
        print("\n".join(f"FAIL: {e}" for e in errors), file=sys.stderr)
        return 1

    syms = dynamic_symbols(data)
    for name, (addr, size) in EXPECTED_SYMBOLS.items():
        found = syms.get(name)
        status = "missing" if found is None else f"0x{found[0]:08x} size={found[1]}"
        print(f"symbol {name:<20s} {status}")
        if found is None:
            errors.append(f"symbol {name} missing from .dynsym")
        elif found != (addr, size):
            errors.append(f"symbol {name} = {found}, expected {(addr, size)}")

    for name, (addr, expected_words) in EXPECTED_ENTRY_WORDS.items():
        words = [u32(data, addr + i * 4) for i in range(len(expected_words))]
        print(f"entry  {name:<20s} @0x{addr:06x}  " + " ".join(f"{w:08x}" for w in words))
        if words != expected_words:
            errors.append(f"{name} words {words} != {expected_words}")

    res_site = EXPECTED_ENTRY_WORDS["wlanResource_res"][0]
    bne_pc = res_site + 4
    bne_word = u32(data, bne_pc)
    target = branch_target(bne_pc, bne_word)
    print(f"res b.ne @0x{bne_pc:06x}: word=0x{bne_word:08x} target=0x{target:06x}")
    if (bne_word & 0x1F) != 1:
        errors.append("res b.ne condition is not NE")
    if target != res_site + 0x94:
        errors.append(f"res b.ne target 0x{target:x} != 0x{res_site + 0x94:x}")

    if errors:
        print("\n".join(f"FAIL: {e}" for e in errors), file=sys.stderr)
        return 1
    print("PASS: A7 C II 2.01 libWlanResource.so matches the pilot_wifi.h fingerprints")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
