#!/usr/bin/env python3
"""Package built STM32H723 firmware from firmware/targets/stm32h723/build.

    python tools/package_h723.py [--build DIR] [--out DIR]

Run it after the normal H723 build (validate.py's fw-h723-package check does
both). It checks that the app is the normal image (not a bench startup test),
that its stamped DriveLink descriptor names the WeAct MiniSTM32H723, this
checkout's full version and the app ELF's SHA-256, that the loader declares the
boot ABI memory_map.json names, and that the loader and the app fit their flash
slots. Then it writes
build/firmware-h723/drivelink-h723-firmware-<version>/:

  drivelink-h723-loader.bin   the loader, flashed at the start of flash over DFU
  drivelink-h723-app.bin      the app, flashed over DFU or used as the OTA image
                              (drivelink-cli ota-upload / the GUI)
  drivelink-h723-loader.elf, drivelink-h723-app.elf
                              symbols, for decoding a crash record (tools/jtag.py)
  memory_map.json, flash_args.json, README.txt, LICENSE.txt, NOTICE.txt,
  THIRD_PARTY_NOTICES.txt, SHA256SUMS

The board uses shared development USB IDs, so this is a development package:
it is not attached to releases while DRIVELINK_H723_RELEASE_ARTIFACT refuses
those IDs.

Exit 0 ok, 1 failure, 2 missing prerequisite. Standard library only.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import sys

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import version  # noqa: E402
from package_common import Failure, Unavailable, say  # noqa: E402
from stamp_h723_descriptor import FIELDS, FORMAT, MAGIC, SCAN, SIZE, STM32H723, VERSION  # noqa: E402

TARGET = ROOT / 'firmware/targets/stm32h723'
BUILD = TARGET / 'build'
NOTICES = TARGET / 'notices/THIRD_PARTY_NOTICES.txt'
MEMORY_MAP = TARGET / 'memory_map.json'
BOARD_WEACT = 4  # hwcaps boards.weact_mini_stm32h723
# Build file stem -> name in the package, with its flash slot.
PARTS = (('drivelink_h723_loader', 'drivelink-h723-loader', 'loader'),
         ('drivelink_h723_app', 'drivelink-h723-app', 'app'))


# Pure helpers

def app_desc(image):
    """(version, elf_sha256 hex) from a stamped WeAct MiniSTM32H723 app image."""
    prefix = image[:SCAN]
    offset = prefix.find(MAGIC)
    if offset < 0 or prefix.find(MAGIC, offset + 1) >= 0 or len(prefix) < offset + SIZE:
        raise Failure(f'expected one DriveLink app descriptor in the first {SCAN} bytes of the app')
    desc = prefix[offset:offset + SIZE]
    if desc[8:12] != bytes((FORMAT, STM32H723, BOARD_WEACT, 0)):
        raise Failure('the app descriptor does not name a WeAct MiniSTM32H723')
    text = desc[VERSION]
    if not text[0] or text[-1]:
        raise Failure('the app descriptor has a missing or unterminated version')
    fields = desc[FIELDS]
    if fields[:8] != fields[8:16] or not any(fields[8:]):
        raise Failure('the app descriptor is not stamped with its ELF SHA-256')
    return text.split(b'\0', 1)[0].decode('utf-8'), fields[8:].hex()


def slots(mmap):
    """{'loader': (origin, size), 'app': (origin, size)} from memory_map.json."""
    try:
        flash = mmap['flash']
        return {name: (int(flash[name]['origin'], 0), int(flash[name]['size_bytes']))
                for name in ('loader', 'app')}
    except (KeyError, TypeError, ValueError) as error:
        raise Failure(f'memory_map.json has no usable flash slots: {error}') from error


# The loader descriptor (stm32_boot/loader_descriptor.hpp): magic, format, boot ABI.
LOADER_MAGIC = b'DLLOADR\n'


def pairing(mmap):
    """(descriptor flash address, boot ABI) from memory_map.json's loader_descriptor."""
    try:
        descriptor = mmap['loader_descriptor']
        return (int(mmap['flash']['loader']['origin'], 0) + int(descriptor['offset']),
                int(descriptor['boot_abi']))
    except (KeyError, TypeError, ValueError) as error:
        raise Failure(f'memory_map.json has no usable loader_descriptor: {error}') from error


def check_loader(loader, offset, boot_abi):
    """The loader image must carry a descriptor declaring `boot_abi` at `offset`."""
    found = loader[offset:offset + len(LOADER_MAGIC) + 2]
    if found[:len(LOADER_MAGIC)] != LOADER_MAGIC or len(found) < len(LOADER_MAGIC) + 2 or not found[-2]:
        raise Failure(f'the loader has no loader descriptor at offset {offset:#x}; rebuild the loader')
    if found[-1] != boot_abi:
        raise Failure(f'the loader declares boot ABI {found[-1]}, memory_map.json {boot_abi}; rebuild the loader')


def package_name(full):
    return f'drivelink-h723-firmware-{full}'


def check_mode(build, app):
    """The app must be the normal image: the build-mode record says `off` for these bytes."""
    record = build / 'drivelink_h723_app.bin.mode'
    expected = ['off', hashlib.sha256(app).hexdigest()]
    if not record.is_file() or record.read_text(encoding='utf-8').splitlines() != expected:
        raise Failure(f'{build} does not hold the normal app (bench startup test or stale build); '
                      'rebuild with DRIVELINK_H723_BENCH_STARTUP=off')


def readme(full, layout, pair):
    loader, app = layout['loader'][0], layout['app'][0]
    descriptor, boot_abi = pair
    return f"""DriveLink firmware {full} for the WeAct MiniSTM32H723

This is a development package. The board enumerates with shared development
USB IDs, so these images are not for distribution.

A new or erased board: enter ROM DFU (hold BOOT0 while pressing NRST), then
flash the loader and the app with STM32CubeProgrammer:
  STM32_Programmer_CLI -c port=USB1 -e all -w drivelink-h723-loader.bin {loader:#010x} -v -w drivelink-h723-app.bin {app:#010x} -v -s {loader:#010x}

A board already running DriveLink: update the app over OTA if its loader
declares boot ABI {boot_abi} or later (the loader descriptor at {descriptor:#010x}); a
loader from an earlier build needs the full flash above once. The loader
keeps the previous app and rolls back if the new one is not confirmed:
  drivelink-cli --endpoint serial://PORT ota-upload drivelink-h723-app.bin
or the GUI's Device page. From the repository, tools/bench_fw.py h723
--app-only --via-port PORT does the same and falls back to DFU.

Recovery: an app that does not start leaves the loader blinking a code (2
blinks: no valid app). 15 blinks come from the app: the loader is older than
it needs; NRST after an OTA rolls back, otherwise flash the loader with it. Hold K1 for 2 s to enter ROM DFU, or hold BOOT0 while
pressing NRST, and flash again. The ELF files decode a crash record
(python tools/jtag.py decode). SHA256SUMS lists every file's SHA-256.
"""


def flash_args(full, layout):
    return {'version': full, 'mcu': 'stm32h723', 'board': 'weact_mini_stm32h723',
            'flash_files': {f'{layout[slot][0]:#010x}': f'{name}.bin' for _, name, slot in PARTS},
            'ota_image': 'drivelink-h723-app.bin'}


def write_text(path, text):
    path.write_text(text.replace('\r\n', '\n'), encoding='utf-8')


# Steps

def build_package(build, out_root, full):
    mmap_text = MEMORY_MAP.read_text(encoding='utf-8')
    mmap = json.loads(mmap_text)
    layout = slots(mmap)
    pair = pairing(mmap)
    for stem, _, slot in PARTS:
        for suffix in ('.bin', '.elf'):
            if not (build / f'{stem}{suffix}').is_file():
                raise Unavailable(f'{build / (stem + suffix)} missing: build the H723 firmware first '
                                  '(python tools/validate.py --only fw-h723)')
        size = (build / f'{stem}.bin').stat().st_size
        if not 0 < size <= layout[slot][1]:
            raise Failure(f'{stem}.bin is {size} bytes; the {slot} slot holds {layout[slot][1]}')
    check_loader((build / 'drivelink_h723_loader.bin').read_bytes(), pair[0] - layout['loader'][0], pair[1])
    app = (build / 'drivelink_h723_app.bin').read_bytes()
    check_mode(build, app)
    app_version, elf_sha = app_desc(app)
    if hashlib.sha256((build / 'drivelink_h723_app.elf').read_bytes()).hexdigest() != elf_sha:
        raise Failure('the app descriptor and the app ELF SHA-256 disagree; rebuild the app')
    if app_version != full:
        raise Failure(f'the app reports {app_version!r} but this checkout is {full!r}; '
                      'reconfigure and rebuild the H723 firmware')
    say(f'H723 firmware {full}')
    out = out_root / package_name(full)
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    for stem, name, _ in PARTS:
        for suffix in ('.bin', '.elf'):
            shutil.copyfile(build / f'{stem}{suffix}', out / f'{name}{suffix}')
    write_text(out / 'memory_map.json', mmap_text)
    write_text(out / 'flash_args.json', json.dumps(flash_args(full, layout), indent=2) + '\n')
    write_text(out / 'README.txt', readme(full, layout, pair))
    write_text(out / 'LICENSE.txt', (ROOT / 'LICENSE').read_text(encoding='utf-8'))
    write_text(out / 'NOTICE.txt', (ROOT / 'NOTICE').read_text(encoding='utf-8'))
    write_text(out / 'THIRD_PARTY_NOTICES.txt', NOTICES.read_text(encoding='utf-8'))
    sums = ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                   for p in sorted(out.iterdir()) if p.is_file())
    (out / 'SHA256SUMS').write_text(sums, encoding='utf-8')
    return out


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--build', type=Path, default=BUILD)
    parser.add_argument('--out', type=Path, default=ROOT / 'build/firmware-h723')
    args = parser.parse_args(argv)
    try:
        out = build_package(args.build.resolve(), args.out.resolve(), version.full())
        say(f'package: {out} ({len(list(out.iterdir()))} files)')
    except Unavailable as error:
        print(f'package_h723: unavailable: {error}', file=sys.stderr)
        return 2
    except (Failure, OSError, ValueError, UnicodeDecodeError) as error:
        print(f'package_h723: failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
