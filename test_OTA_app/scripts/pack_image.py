#!/usr/bin/env python3
"""Pack a raw app .bin into a flashable slot image.

Layout:
  [0x000 .. 0x0FF]  app_header_t (magic/version/flag/size/crc) + padding 0xFF
  [0x100 ..      ]  application image (vector table at IMAGE_OFFSET)

CRC matches the STM32F4 hardware CRC peripheral when fed byte-by-byte
through CRC->DR (poly 0x04C11DB7, init 0xFFFFFFFF, no refin/refout/xorout).
"""

from __future__ import annotations

import argparse
import struct
from pathlib import Path

OTA_MAGIC = 0x4F544131  # "OTA1"
IMAGE_OFFSET = 0x100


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


def pack(bin_path: Path, out_path: Path, version: int, flag: int = 0) -> None:
    image = bin_path.read_bytes()
    if not image:
        raise SystemExit(f"empty image: {bin_path}")

    size = len(image)
    # The F4 CRC unit consumes 32-bit words; zero-pad the tail.
    pad = (-size) % 4
    crc = stm32_crc32(image + b"\x00" * pad)
    header = struct.pack("<IIIII", OTA_MAGIC, version, flag, size, crc)

    slot = bytearray([0xFF] * IMAGE_OFFSET)
    slot[: len(header)] = header
    slot.extend(image)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(slot)

    print(f"magic   : 0x{OTA_MAGIC:08X}")
    print(f"version : {version}")
    print(f"size    : {size} bytes")
    print(f"crc32   : 0x{crc:08X}")
    print(f"output  : {out_path} ({len(slot)} bytes total)")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", required=True, type=Path, help="raw app .bin (linked at IMAGE_OFFSET)")
    p.add_argument("--out", required=True, type=Path, help="packed slot image path")
    p.add_argument("--version", required=True, type=int, help="app_header_t.version")
    p.add_argument("--flag", type=int, default=0, help="app_header_t.flag")
    p.add_argument("--slot-base", default=None, help="informational flash base (unused for packing)")
    args = p.parse_args()
    if args.slot_base:
        print(f"slot-base (info): {args.slot_base}")
    pack(args.bin, args.out, args.version, args.flag)


if __name__ == "__main__":
    main()
