"""Complete the DriveLink descriptor in an STM32 application binary (multi_controller/D-116).

The app carries a 104-byte format 2 placeholder right after its vector table,
with the magic, format, MCU, board, capability hash, version and image name
already compiled in.
This fills the build ID and the ELF SHA-256: the SHA-256 of the linked ELF
file, which `jtag.py` matches when it decodes a crash.

The STM32H723 app by default; `--mcu stm32f411 --image NAME` for an aux F411
app (aux_controller 10a, aux_controller/D-30), whose bootloader checks the descriptor.

    python tools/stamp_h723_descriptor.py [--mcu stm32f411 --image NAME] BIN ELF
"""
import argparse
import hashlib
from pathlib import Path
import sys


MAGIC = b'DLAPP\0\r\n'
SCAN = 4096
SIZE = 104
FORMAT = 2
STM32H723 = 3  # hwcaps mcu_kinds.stm32h723
STM32F411 = 2  # hwcaps mcu_kinds.stm32f411
MCUS = {'stm32h723': STM32H723, 'stm32f411': STM32F411}
VERSION = slice(16, 48)
FIELDS = slice(48, 88)  # build_id[8] | elf_sha256[32]
IMAGE = slice(88, 104)  # NUL-padded image name
IMAGE_NAME = b'stm32h723'


def stamp(image, elf, mcu=STM32H723, image_name=IMAGE_NAME):
    """Return `image` with its descriptor filled from `elf`'s bytes.

    The descriptor must name `mcu` (an hwcaps MCU kind) and `image_name`."""
    prefix = image[:SCAN]
    offset = prefix.find(MAGIC)
    if offset < 0 or prefix.find(MAGIC, offset + 1) >= 0 or len(prefix) < offset + SIZE:
        raise ValueError('expected one DriveLink app descriptor in the first 4 KB')
    desc = image[offset:offset + SIZE]
    if desc[8] != FORMAT or desc[9] != mcu or not any(desc[10:12]):
        raise ValueError(f'not a DriveLink app descriptor for MCU kind {mcu}')
    if desc[IMAGE] != image_name.ljust(IMAGE.stop - IMAGE.start, b'\0'):
        raise ValueError(f'expected the {image_name.decode()} image name in the app descriptor')
    version = desc[VERSION]
    if not version[0] or version[-1]:
        raise ValueError('missing or unterminated app version')
    if not elf.startswith(b'\x7fELF'):
        raise ValueError('expected an ELF file')
    digest = hashlib.sha256(elf).digest()
    fields = digest[:8] + digest
    previous = desc[FIELDS]
    if previous == fields:
        return image
    if any(previous):
        raise ValueError('descriptor already stamped for a different ELF')
    stamped = bytearray(image)
    stamped[offset + FIELDS.start:offset + FIELDS.stop] = fields
    return bytes(stamped)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--mcu', choices=sorted(MCUS), default='stm32h723')
    parser.add_argument('--image', help='the image name the descriptor holds (default: stm32h723)')
    parser.add_argument('bin', type=Path)
    parser.add_argument('elf', type=Path)
    args = parser.parse_args(argv)
    if args.mcu != 'stm32h723' and not args.image:
        parser.error('--image names the image for that MCU')
    name = args.image.encode() if args.image else IMAGE_NAME
    image_path, elf_path = args.bin, args.elf
    original = image_path.read_bytes()
    stamped = stamp(original, elf_path.read_bytes(), MCUS[args.mcu], name)
    if stamped != original:
        temp = image_path.with_suffix('.descriptor.tmp')
        temp.write_bytes(stamped)
        temp.replace(image_path)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(f'stamp_h723_descriptor: {error}') from error
