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
PICO2_FLASH_END = DEFAULT_FLASH_BASE + 4 * 1024 * 1024
BLOCK_PAYLOAD_BYTES = 256
BLOCK_DATA_FIELD_BYTES = 476
RP2350_IMAGE_DEF_START_MAGIC = 0xFFFFDED3
RP2350_IMAGE_DEF_END_MAGIC = 0xAB123579
_IMAGE_TYPE_ITEM = 0x42
_LAST_ITEM = 0xFF
_IMAGE_TYPE_MASK = 0x773F
_RP2350_ARM_SECURE_EXE = 0x1021
_UF2_BLOCK = struct.Struct('<8I476sI')


class Uf2Error(ValueError):
    """Raised when the input binary is empty or lacks a valid RP2350 header."""


def has_rp2350_image_def(blob: bytes) -> bool:
    """Validate a Pico SDK IMAGE_DEF block for an RP2350 secure Arm executable."""
    magic = struct.pack('<I', RP2350_IMAGE_DEF_START_MAGIC)
    for offset in range(0, min(len(blob), 4096) - 3, 4):
        if blob[offset:offset + 4] != magic:
            continue
        cursor = offset + 4
        end = min(len(blob), offset + 0x180)
        arm_image = False
        while cursor + 4 <= end:
            (item,) = struct.unpack_from('<I', blob, cursor)
            kind = item & 0xFF
            if kind == _LAST_ITEM:
                if cursor + 12 > end or (item >> 8) != (cursor - offset - 4) // 4:
                    break
                link, marker = struct.unpack_from('<iI', blob, cursor + 4)
                destination = offset + link
                if (arm_image and marker == RP2350_IMAGE_DEF_END_MAGIC and link % 4 == 0
                        and 0 <= destination <= len(blob) - 4 and blob[destination:destination + 4] == magic):
                    return True
                break
            size_mask = 0xFFFF if kind & 0x80 else 0xFF
            words = (item >> 8) & size_mask
            if words == 0 or cursor + 4 * words > end:
                break
            if kind == _IMAGE_TYPE_ITEM:
                arm_image = words == 1 and ((item >> 16) & _IMAGE_TYPE_MASK) == _RP2350_ARM_SECURE_EXE
            cursor += 4 * words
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
    num_blocks = (len(blob) + BLOCK_PAYLOAD_BYTES - 1) // BLOCK_PAYLOAD_BYTES
    image_end = base_addr + num_blocks * BLOCK_PAYLOAD_BYTES
    if image_end > (1 << 32):
        raise Uf2Error('UF2 flash address exceeds 32 bits')
    if require_rp2350_image_def:
        if (base_addr != DEFAULT_FLASH_BASE or image_end > PICO2_FLASH_END
                or family_id != RP2350_ARM_S_FAMILY_ID):
            raise Uf2Error('RP2350 Arm-S image must fit the Pico 2 flash region at the XIP base')
        if not has_rp2350_image_def(blob):
            raise Uf2Error('input binary is missing a valid RP2350 Arm-S IMAGE_DEF in the first 4 KiB')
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


def validate_fixture_uf2(path: Path) -> None:
    """Require the output format and bounds of the Pico 2 fixture build."""
    size = path.stat().st_size
    total, tail = divmod(size, _UF2_BLOCK.size)
    if tail or not 0 < total <= (PICO2_FLASH_END - DEFAULT_FLASH_BASE) // BLOCK_PAYLOAD_BYTES:
        raise Uf2Error('invalid Pico 2 UF2 file size')
    image = bytearray()
    with path.open('rb') as stream:
        for idx in range(total):
            raw = stream.read(_UF2_BLOCK.size)
            if len(raw) != _UF2_BLOCK.size:
                raise Uf2Error('truncated Pico 2 UF2 block')
            block = _UF2_BLOCK.unpack(raw)
            expected = (UF2_MAGIC_START0, UF2_MAGIC_START1, UF2_FLAG_FAMILY_ID_PRESENT,
                        DEFAULT_FLASH_BASE + idx * BLOCK_PAYLOAD_BYTES, BLOCK_PAYLOAD_BYTES,
                        idx, total, RP2350_ARM_S_FAMILY_ID)
            if block[:8] != expected or block[9] != UF2_MAGIC_END:
                raise Uf2Error(f'invalid Pico 2 UF2 block {idx}')
            image.extend(block[8][:BLOCK_PAYLOAD_BYTES])
    if not has_rp2350_image_def(image):
        raise Uf2Error('Pico 2 UF2 is missing a valid RP2350 Arm-S IMAGE_DEF')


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
