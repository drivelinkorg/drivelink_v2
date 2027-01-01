#!/usr/bin/env python3
"""Package the built STM32F411 aux images from aux_controller/targets/stm32f411/build.

    python tools/package_f411.py [--build DIR] [--out DIR]

Run it after the F411 builds (validate.py's aux-f411 check does both). There is
one package for each image: f411_spi, f411_i2c (400 kHz) and f411_i2c_100khz.
It checks that the app is the normal image, that the stamped descriptors of the
app and the bootloader name the board of the bus, this checkout's full version
and their ELF's SHA-256, and that both fit their flash region. Then it writes
build/firmware-f411/drivelink-firmware-<version>-<image>/ with its zip:

  drivelink-f411-bootloader.bin   the aux bootloader of the image's bus
  drivelink-f411-app.bin          the app, also the file for an update through the main
  drivelink-f411-record.bin       the installed-image record that names this app; without it
                                  the bootloader doesn't start an app written over DFU
  package.json                    the package record (packaging/channels/README.md)
  README.txt, LICENSE.txt, NOTICE.txt, THIRD_PARTY_NOTICES.txt, SHA256SUMS

and the ELF files in drivelink-symbols-<version>-<image>.zip.

While the board uses shared development USB IDs the record keeps the packages
out of the public channels, and DRIVELINK_F411_RELEASE_ARTIFACT refuses a
release build.

Exit 0 ok, 1 failure, 2 missing prerequisite. Standard library only.
"""
import argparse
import binascii
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import sys

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import package_record
import version
from firmware_package import Package, check_mode, stm32_app, usb_reason
from package_common import Failure, Unavailable, say

TARGET = ROOT / 'aux_controller/targets/stm32f411'
NOTICES = TARGET / 'notices/THIRD_PARTY_NOTICES.txt'
USB_IDENTITY = TARGET / 'config/usb_identity.h'
MCU = 'stm32f411'


@dataclass(frozen=True)
class Image:
    name: str         # in the app descriptor and the package
    folder: str       # below the target's build folder
    mode: str         # what the build-mode record says for the normal app
    bus: str
    board: str
    clock_hz: int = 0

    @property
    def bus_record(self):
        return {'type': self.bus, **({'clock_hz': self.clock_hz} if self.clock_hz else {})}

    @property
    def description(self):
        clock = f' at {self.clock_hz // 1000} kHz' if self.clock_hz else ''
        return f'WeAct Black Pill F411, aux on {self.bus.upper()}{clock}'


IMAGES = (Image('f411_spi', '.', 'off', 'spi', 'weact_blackpill_f411_aux_spi'),
          Image('f411_i2c', 'i2c', 'i2c', 'i2c', 'weact_blackpill_f411_aux_i2c', 400000),
          Image('f411_i2c_100khz', 'i2c-100khz', 'i2c_100khz', 'i2c', 'weact_blackpill_f411_aux_i2c', 100000))


def installed_record(app):
    """The installed-image record for `app`, in the layout of aux_bootloader/record.hpp."""
    body = b''.join([b'DLIR', bytes((1, 0, 0, 0)), len(app).to_bytes(4, 'little'), hashlib.sha256(app).digest()])
    return body + binascii.crc32(body).to_bytes(4, 'little')


def readme(full, image, regions):
    boot, record, app = (regions[name]['origin'] for name in ('boot', 'record', 'app'))
    return f"""DriveLink aux firmware {full}, image {image.name}
{image.description}

The board enumerates with shared development USB IDs, so these images are not
for distribution.

The image must match how the aux is wired to the main: SPI, or I2C with the
bus clock that the main uses.

A new board, or to recover one: enter ROM DFU (hold BOOT0, press and release
NRST, release BOOT0), then flash the three files with STM32CubeProgrammer, the
record last:
  STM32_Programmer_CLI -c port=USB1 -w drivelink-f411-bootloader.bin {boot} -v -w drivelink-f411-app.bin {app} -v -w drivelink-f411-record.bin {record} -v -s {boot}

An aux that runs DriveLink: update the app through its main:
  drivelink-cli --endpoint serial://PORT aux-update drivelink-f411-app.bin

The ELF files in drivelink-symbols-{full}-{image.name}.zip decode an address.
SHA256SUMS lists every file's SHA-256.
"""


def build_package(image, build, out_root, full):
    regions = json.loads((TARGET / 'memory_map.json').read_text(encoding='utf-8'))['flash']
    folder = build / image.folder
    app = folder / 'drivelink_f411_app.bin'
    boot = folder / f'drivelink_f411_boot_{image.bus}.bin'
    mcu, board = package_record.mcu(MCU)['id'], package_record.board(image.board)['id']
    for binary, region, name in ((app, 'app', image.name), (boot, 'boot', f'f411_boot_{image.bus}')):
        elf = binary.with_suffix('.elf')
        for path in (binary, elf):
            if not path.is_file():
                raise Unavailable(f'{path} missing: build the F411 images first (python tools/validate.py --only aux-f411)')
        size = binary.stat().st_size
        if not 0 < size <= regions[region]['size_bytes']:
            raise Failure(f'{binary.name} is {size} bytes; its region holds {regions[region]["size_bytes"]}')
        what = 'app' if region == 'app' else 'bootloader'
        stm32_app(binary.read_bytes(), elf.read_bytes(), full, mcu=mcu, board=board, name=name, what=what)
    check_mode(app, image.mode)
    say(f'F411 firmware {full}, image {image.name}')
    package = Package(out_root, full, image.name)
    for source, name, role, region in ((boot, 'drivelink-f411-bootloader', 'bootloader', 'boot'),
                                       (app, 'drivelink-f411-app', 'app', 'app')):
        package.add(source, f'{name}.bin', role, int(regions[region]['origin'], 16))
        package.add_symbols(source.with_suffix('.elf'), f'{name}.elf')
    package.add(installed_record(app.read_bytes()), 'drivelink-f411-record.bin', 'record',
                int(regions['record']['origin'], 16))
    package.text('README.txt', readme(full, image, regions))
    return package.finish(NOTICES, role='aux', mcu_name=MCU, boards=[image.board], description=image.description,
                          methods=['dfu', 'aux_update', 'aux_recover'], bus=image.bus_record,
                          not_public=usb_reason(USB_IDENTITY))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--build', type=Path, default=TARGET / 'build')
    parser.add_argument('--out', type=Path, default=ROOT / 'build/firmware-f411')
    args = parser.parse_args(argv)
    try:
        full = version.full()
        for image in IMAGES:
            build_package(image, args.build.resolve(), args.out.resolve(), full)
    except Unavailable as error:
        print(f'package_f411: unavailable: {error}', file=sys.stderr)
        return 2
    except (Failure, OSError, ValueError) as error:
        print(f'package_f411: failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
