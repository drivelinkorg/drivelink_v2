"""Complete the DriveLink descriptor in an STM32H723 application binary (multi_controller/D-116).

The app carries a 104-byte format 2 placeholder right after its vector table,
with the magic, format, MCU, board, capability hash, version and image name
already compiled in.
This fills the build ID and the ELF SHA-256: the SHA-256 of the linked ELF
file, which `jtag.py` matches when it decodes a crash.
"""
import hashlib
from pathlib import Path
import sys


MAGIC = b'DLAPP\0\r\n'
SCAN = 4096
SIZE = 104
FORMAT = 2
STM32H723 = 3  # hwcaps mcu_kinds.stm32h723
VERSION = slice(16, 48)
FIELDS = slice(48, 88)  # build_id[8] | elf_sha256[32]
IMAGE = slice(88, 104)  # NUL-padded image name
IMAGE_NAME = b'stm32h723'


def stamp(image, elf):
    """Return `image` with its descriptor filled from `elf`'s bytes."""
    prefix = image[:SCAN]
    offset = prefix.find(MAGIC)
    if offset < 0 or prefix.find(MAGIC, offset + 1) >= 0 or len(prefix) < offset + SIZE:
        raise ValueError('expected one DriveLink app descriptor in the first 4 KB')
    desc = image[offset:offset + SIZE]
    if desc[8] != FORMAT or desc[9] != STM32H723 or not any(desc[10:12]):
        raise ValueError('not an STM32H723 DriveLink app descriptor')
    if desc[IMAGE] != IMAGE_NAME.ljust(IMAGE.stop - IMAGE.start, b'\0'):
        raise ValueError('expected the stm32h723 image name in the app descriptor')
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


def main():
    image_path, elf_path = Path(sys.argv[1]), Path(sys.argv[2])
    original = image_path.read_bytes()
    stamped = stamp(original, elf_path.read_bytes())
    if stamped != original:
        temp = image_path.with_suffix('.descriptor.tmp')
        temp.write_bytes(stamped)
        temp.replace(image_path)


if __name__ == '__main__':
    try:
        main()
    except (IndexError, OSError, ValueError) as error:
        raise SystemExit(f'stamp_h723_descriptor: {error}') from error
