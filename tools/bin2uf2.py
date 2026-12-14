#!/usr/bin/env python3
"""Convert a raw RP2350 ARM-S binary image into a UF2 file (stdlib only).

Used by fixture/CMakeLists.txt with PICO_NO_PICOTOOL=1 so CI and local builds
produce deterministic .uf2 images without a host picotool binary.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import struct
import sys

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
UF2_FLAG_FAMILY_ID_PRESENT = 0x00002000

RP2350_ARM_S_FAMILY_ID = 0xE48BFF59
DEFAULT_FLASH_BASE = 0x10000000
BLOCK_PAYLOAD_BYTES = 256
BLOCK_DATA_FIELD_BYTES = 476
RP2350_IMAGE_DEF_START_MAGIC = 0xFFFFDED3


class Uf2Error(ValueError):
    """Raised when the input binary is empty or lacks a valid RP2350 header."""


def has_rp2350_image_def(blob: bytes) -> bool:
    """Return True if the first 4 KiB contain an aligned RP2350 IMAGE_DEF block marker."""
    limit = min(len(blob), 4096)
    magic_bytes = struct.pack('<I', RP2350_IMAGE_DEF_START_MAGIC)
    for offset in range(0, limit - 3, 4):
        if blob[offset:offset + 4] == magic_bytes:
            return True
    return False


def bin_to_uf2(
    blob: bytes,
    *,
    base_addr: int = DEFAULT_FLASH_BASE,
    family_id: int = RP2350_ARM_S_FAMILY_ID,
    require_rp2350_image_def: bool = False,
) -> bytes:
    """Encode raw binary `blob` into 512-byte UF2 blocks."""
    if not blob:
        raise Uf2Error('input binary is empty')
    if base_addr < 0 or base_addr & 0xFF:
        raise Uf2Error(f'base address 0x{base_addr:x} must be 256-byte aligned and non-negative')
    if require_rp2350_image_def and not has_rp2350_image_def(blob):
        raise Uf2Error('input binary is missing an RP2350 IMAGE_DEF block (0xFFFFDED3) in the first 4 KiB')

    num_blocks = (len(blob) + BLOCK_PAYLOAD_BYTES - 1) // BLOCK_PAYLOAD_BYTES
    out = bytearray(num_blocks * 512)
    for block_no in range(num_blocks):
        start = block_no * BLOCK_PAYLOAD_BYTES
        chunk = blob[start:start + BLOCK_PAYLOAD_BYTES]
        padded = chunk.ljust(BLOCK_DATA_FIELD_BYTES, b'\x00')
        target_addr = base_addr + start
        offset = block_no * 512
        struct.pack_into(
            '<8I476sI',
            out,
            offset,
            UF2_MAGIC_START0,
            UF2_MAGIC_START1,
            UF2_FLAG_FAMILY_ID_PRESENT,
            target_addr,
            BLOCK_PAYLOAD_BYTES,
            block_no,
            num_blocks,
            family_id,
            padded,
            UF2_MAGIC_END,
        )
    return bytes(out)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--input', required=True, type=Path, help='Input .bin file')
    parser.add_argument('--output', required=True, type=Path, help='Output .uf2 file')
    parser.add_argument(
        '--base',
        default=hex(DEFAULT_FLASH_BASE),
        help=f'Flash base address (default {hex(DEFAULT_FLASH_BASE)})',
    )
    parser.add_argument(
        '--family',
        default=hex(RP2350_ARM_S_FAMILY_ID),
        help=f'UF2 family ID (default {hex(RP2350_ARM_S_FAMILY_ID)})',
    )
    parser.add_argument(
        '--require-rp2350-image-def',
        action='store_true',
        help='Verify RP2350 IMAGE_DEF marker in first 4 KiB before converting',
    )
    args = parser.parse_args(argv)

    try:
        base_addr = int(args.base, 0)
        family_id = int(args.family, 0)
        blob = args.input.read_bytes()
        uf2 = bin_to_uf2(
            blob,
            base_addr=base_addr,
            family_id=family_id,
            require_rp2350_image_def=args.require_rp2350_image_def,
        )
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(uf2)
    except (OSError, ValueError) as exc:
        print(f'bin2uf2: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
