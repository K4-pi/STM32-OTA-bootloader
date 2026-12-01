#!/usr/bin/env python3
"""Corrupt a packed slot image so CRC verification fails.

Keeps the header size field intact, flips one payload byte after IMAGE_OFFSET.
Useful for testing bootloader trial/retry/rollback.
"""

from __future__ import annotations

import argparse
from pathlib import Path

IMAGE_OFFSET = 0x100


def corrupt(in_path: Path, out_path: Path, offset: int | None) -> None:
    data = bytearray(in_path.read_bytes())
    if len(data) <= IMAGE_OFFSET:
        raise SystemExit("input too small — expected packed slot image")

    # Default: flip first byte of the vector table / image
    off = IMAGE_OFFSET if offset is None else offset
    if off < IMAGE_OFFSET or off >= len(data):
        raise SystemExit(f"offset {off} out of image range [{IMAGE_OFFSET}, {len(data)})")

    before = data[off]
    data[off] ^= 0xFF
    after = data[off]

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(data)
    print(f"flipped byte @ 0x{off:X}: 0x{before:02X} -> 0x{after:02X}")
    print(f"output: {out_path}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--in", dest="inp", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--offset", type=lambda s: int(s, 0), default=None,
                   help="byte offset inside packed image (default: IMAGE_OFFSET)")
    args = p.parse_args()
    corrupt(args.inp, args.out, args.offset)


if __name__ == "__main__":
    main()
