#!/usr/bin/env python3
"""Build a single boot_meta_t binary for initial flashing.

CRC matches STM32F4 hardware CRC over the first 5 little-endian words.
"""

from __future__ import annotations

import argparse
import struct
from pathlib import Path

META_MAGIC = 0x4D455441  # "META"
META_STATE = {
    "blank": 0xFFFFFFFF,
    "trial": 1,
    "confirmed": 2,
    "rolled_back": 3,
}


def stm32_crc32(data: bytes) -> int:
    crc = 0xFFFFFFFF
    poly = 0x04C11DB7
    for b in data:
        crc ^= (b << 24) & 0xFFFFFFFF
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) & 0xFFFFFFFF) ^ poly
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--slot", choices=["A", "B"], required=True)
    p.add_argument("--state", choices=sorted(META_STATE), default="trial")
    p.add_argument("--retry", type=int, default=0)
    p.add_argument("--seq", type=int, default=1)
    p.add_argument("--out", type=Path, required=True)
    args = p.parse_args()

    active = 0 if args.slot == "A" else 1
    body = struct.pack(
        "<IIIII",
        META_MAGIC,
        active,
        META_STATE[args.state],
        args.retry,
        args.seq,
    )
    crc = stm32_crc32(body)
    rec = body + struct.pack("<I", crc)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(rec)
    print(f"slot={args.slot} state={args.state} retry={args.retry} seq={args.seq}")
    print(f"crc=0x{crc:08X} -> {args.out} ({len(rec)} bytes)")


if __name__ == "__main__":
    main()
