#!/usr/bin/env python3
"""Package one built ESP32-S3 firmware image, of the main or of the aux.

    python tools/package_fw.py [--image generic|r8-xip|r2-xip] [--build DIR] [--out DIR]
    python tools/package_fw.py --image s3aux_spi|s3aux_i2c|s3aux_i2c_100khz [...]

Run it in the exported ESP-IDF environment after `idf.py build` of that image
(validate.py's fw-s3-package and aux-s3 checks build and package all of them).
The build defaults to the image's own directory. It reads flasher_args.json,
checks that the build's settings are the image's (tools/s3_images.py, for the
main), that the app image's embedded version is this checkout's full version,
its DriveLink descriptor names the image and its project name is the
firmware's, and that the app takes at most 75 % of the smallest app slot in the
build's partition table (0x1F0000 in the main's 4 MB table), then writes
build/firmware/drivelink-firmware-<version>-<name>/ (build/firmware-s3aux/ for
the aux), where <name> is the image's release name (esp32s3, esp32s3-r8-xip,
esp32s3-r2-xip, or the aux image's):

  drivelink-merged.bin    one image for an erased or new board, flashed at 0x0
  bootloader.bin, partition-table.bin, ota_data_initial.bin (main), drivelink-app.bin
                          the parts, at the offsets in flash_args.json
  drivelink-app.bin       of the main also the OTA image (drivelink-cli ota-upload / the GUI)
  package.json            the package record (packaging/channels/README.md)
  flash_args.json, README.txt, LICENSE.txt, NOTICE.txt,
  THIRD_PARTY_NOTICES.txt, SHA256SUMS

and the same files, without a folder, in drivelink-firmware-<version>-<name>.zip
beside it: the release asset. The app's ELF, for decoding a crash backtrace, is in
drivelink-symbols-<version>-<name>.zip.

Exit 0 ok, 1 failure, 2 missing prerequisite. Standard library and esptool
(part of the ESP-IDF environment).
"""
import argparse
from dataclasses import dataclass, field
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import s3_images
import version
from firmware_package import Package
from package_common import Failure, Unavailable, run_logged, say

TARGET = ROOT / 'firmware/targets/esp32s3'
AUX_TARGET = ROOT / 'aux_controller/targets/esp32s3'
PROJECT = 'drivelink_v2'
AUX_PROJECT = 'drivelink_aux_s3'
# Its notices also cover the aux: the same ESP-IDF with fewer of its parts, and no other library.
NOTICES = TARGET / 'notices/THIRD_PARTY_NOTICES.txt'
MERGED = 'drivelink-merged.bin'
APP_DESC_MAGIC = 0xABCD5432
IMAGE_MAGIC = 0xE9
# Every main image is built for the 4 MB table (firmware/targets/esp32s3/README.md, Partitions).
FLASH_SIZE = '4MB'
FLASH_MB = {'4MB': 4, '16MB': 16}  # esptool's name for it -> the record's needs.flash_mb
AUX_FLASH_SIZE = '16MB'  # the aux devkit's N16R8 module
# An app past this share of its slot fails the package, leaving
# room for the features to come before an OTA update no longer fits.
SLOT_PERCENT = 75
# esp_partition_info_t: magic, type, subtype, offset, size, label[16], flags.
PARTITION_ENTRY = struct.Struct('<2sBBII16sI')
PARTITION_MAGIC = b'\xaa\x50'
PARTITION_MD5_MAGIC = b'\xeb\xeb'
PARTITION_TYPE_APP = 0x00


@dataclass(frozen=True)
class Image:
    """What differs between the packages of the ESP32-S3 images."""
    name: str                 # in the app descriptor and the package
    project: str
    build: Path
    out: str
    boards: str               # what the README says about the boards
    flash_size: str
    record: dict = field(default_factory=dict)  # package_record.firmware's arguments

    @property
    def parts(self):
        """Build-relative file -> (name in the package, role in the record)."""
        ota = {} if self.is_aux else {'ota_data_initial.bin': ('ota_data_initial.bin', 'ota_data')}
        return {'bootloader/bootloader.bin': ('bootloader.bin', 'bootloader'),
                'partition_table/partition-table.bin': ('partition-table.bin', 'partition_table'), **ota,
                f'{self.project}.bin': ('drivelink-app.bin', 'app')}

    @property
    def is_aux(self):
        return self.project == AUX_PROJECT


def main_image(image):
    psram = {'r8-xip': 'octal', 'r2-xip': 'quad'}.get(image)
    return Image(s3_images.name(image), PROJECT, s3_images.build_dir(image, TARGET), 'build/firmware',
                 s3_images.BOARDS[image], FLASH_SIZE,
                 dict(role='main', mcu_name='esp32s3', boards=['esp32s3_devkit'], methods=['serial_rom', 'ota'],
                      description=s3_images.DESCRIPTIONS[image], needs={'flash_mb': FLASH_MB[FLASH_SIZE], **({'psram': psram} if psram else {})}))


# Image name -> (its folder below the target's build folder, the bus clock of an I2C image).
AUX_IMAGES = {'s3aux_spi': ('spi', None), 's3aux_i2c': ('i2c', 400000), 's3aux_i2c_100khz': ('i2c_100khz', 100000)}


def aux_image(name):
    folder, clock = AUX_IMAGES[name]
    bus = {'type': 'i2c', 'clock_hz': clock} if clock else {'type': 'spi'}
    wired = f'I2C at {clock // 1000} kHz' if clock else 'SPI'
    return Image(name, AUX_PROJECT, AUX_TARGET / 'build' / folder, 'build/firmware-s3aux',
                 f'For an ESP32-S3-DevKitC-1 (N16R8) as an aux controller on {wired}. The image must match\n'
                 'how the aux is wired to the main.', AUX_FLASH_SIZE,
                 dict(role='aux', mcu_name='esp32s3', boards=[f'esp32s3_aux_devkit_{bus["type"]}'],
                      methods=['serial_rom'], description=f'ESP32-S3-DevKitC-1 (N16R8), aux on {wired}', bus=bus,
                      needs={'flash_mb': FLASH_MB[AUX_FLASH_SIZE]},
                      # distribution/D-37: until DU12 has checked the image's descriptor on a board.
                      not_public='Its app descriptor has not been checked on a board yet'))


# Pure helpers

def app_desc(image):
    """(version, project_name, idf_ver) from an ESP app image's esp_app_desc_t.

    The descriptor follows the 24-byte image header and the first segment's
    8-byte header: magic, secure_version, 2 reserved words, version[32],
    project_name[32], time[16], date[16], idf_ver[32].
    """
    if len(image) < 176 or image[0] != IMAGE_MAGIC:
        raise Failure('not an ESP app image')
    magic, = struct.unpack_from('<I', image, 32)
    if magic != APP_DESC_MAGIC:
        raise Failure(f'no app descriptor (magic {magic:#x})')

    def text(offset, size):
        return image[offset:offset + size].split(b'\0', 1)[0].decode('ascii', 'replace')
    return text(48, 32), text(80, 32), text(144, 32)


def flash_layout(args, parts):
    """[(offset int, build-relative file)] from flasher_args.json, sorted by offset."""
    files = args.get('flash_files')
    if not isinstance(files, dict) or not files:
        raise Failure('flasher_args.json has no flash_files')
    layout = sorted((int(offset, 16), path) for offset, path in files.items())
    unknown = [path for _, path in layout if path not in parts]
    if unknown or len(layout) != len(parts):
        raise Failure(f'unexpected flash files {sorted(files.values())}; expected {sorted(parts)}')
    return layout


def app_slot(table):
    """The size of the smallest app partition in a binary partition table."""
    sizes = []
    for start in range(0, len(table) - PARTITION_ENTRY.size + 1, PARTITION_ENTRY.size):
        magic, kind, _subtype, _offset, size, _label, _flags = PARTITION_ENTRY.unpack_from(table, start)
        if magic != PARTITION_MAGIC:
            if magic in (PARTITION_MD5_MAGIC, b'\xff\xff'):
                break
            raise Failure(f'the partition table has no entry magic at {start:#x}')
        if kind == PARTITION_TYPE_APP:
            if not size:
                raise Failure(f'the partition table has an empty app partition at {start:#x}')
            sizes.append(size)
    if not sizes:
        raise Failure('the partition table has no app partition')
    return min(sizes)


def check_size(app_size, slot):
    """The app's share of its slot in percent; fail past SLOT_PERCENT."""
    if app_size * 100 > slot * SLOT_PERCENT:
        limit = slot * SLOT_PERCENT // 100
        raise Failure(f'the app is {app_size} bytes, {app_size * 100 / slot:.2f} % of its {slot:#x} slot and '
                      f'{app_size - limit} bytes over the size check\'s {SLOT_PERCENT} % ({limit} bytes)')
    return app_size * 100 / slot


def check_build(image, header, settings):
    """Fail unless the build is the image's: its sdkconfig.h and the flash size."""
    found = s3_images.problems(image, header)
    if found:
        raise Failure(f'the build is not the {image} image: ' + '; '.join(found) +
                      f' ({s3_images.STALE_HINT})')
    if settings.get('flash_size') != FLASH_SIZE:
        raise Failure(f'flasher_args.json has flash size {settings.get("flash_size")!r}, expected {FLASH_SIZE!r}')


def readme(full, idf, chip, settings, layout, image):
    parts = ' '.join(f'{offset:#x} {image.parts[path][0]}' for offset, path in layout)
    flash = (f'--flash_mode {settings["flash_mode"]} --flash_size {settings["flash_size"]} '
             f'--flash_freq {settings["flash_freq"]}')
    name = {'esp32s3': 'ESP32-S3'}.get(chip, chip.upper())
    command = f'  esptool.py --chip {chip} -p PORT -b 921600 write_flash {flash}'
    what = 'aux firmware' if image.is_aux else 'firmware'
    flashing = f"""Flash the board:
{command} 0x0 {MERGED}

An aux on an ESP32-S3 is updated the same way: it has no update through its main.
""" if image.is_aux else f"""New board, or a board to reset: the merged image also overwrites NVS (its
gaps are blank), so the saved layout and parameters are lost:
{command} 0x0 {MERGED}

The separate parts keep NVS (the saved layout and parameters):
{command} {parts}

Update a running board with OTA instead; it keeps NVS and rolls back on a
failed boot (the board must already run the dual-slot partition table):
  drivelink-cli --endpoint serial://PORT ota-upload drivelink-app.bin
or the GUI's Device page. Update with the same image the board runs: an
image for other PSRAM may not boot, and the board then rolls back.
"""
    return f"""DriveLink {what} {full}, image {image.name}, for the {name} ({settings['flash_size']} flash)
Built with ESP-IDF {idf}.

{image.boards}

{flashing}
drivelink.elf in drivelink-symbols-{full}-{image.name}.zip decodes a crash backtrace
(xtensa-esp32s3-elf-addr2line -e drivelink.elf ADDRESSES). SHA256SUMS lists
every file's SHA-256.
"""


# Steps

def merge(out, chip, settings, layout, build, log):
    argv = [sys.executable, '-m', 'esptool', '--chip', chip, 'merge_bin', '-o', out / MERGED,
            '--flash_mode', settings['flash_mode'], '--flash_size', settings['flash_size'],
            '--flash_freq', settings['flash_freq']]
    for offset, path in layout:
        argv += [f'{offset:#x}', build / path]
    run_logged(argv, log)


def build_package(image, build, out_root, full, check=None):
    """Check the build and write the package. `check(header, settings)` refuses a build with other settings."""
    flasher = build / 'flasher_args.json'
    if not flasher.is_file():
        raise Unavailable(f'{flasher} missing: build the firmware first (idf.py build)')
    meta = json.loads(flasher.read_text(encoding='utf-8'))
    layout = flash_layout(meta, image.parts)
    settings = meta['flash_settings']
    chip = meta['extra_esptool_args']['chip']
    if check:
        check((build / 'config/sdkconfig.h').read_text(encoding='utf-8'), settings)
    if settings.get('flash_size') != image.flash_size:
        raise Failure(f'flasher_args.json has flash size {settings.get("flash_size")!r}, expected {image.flash_size!r}')
    app = (build / f'{image.project}.bin').read_bytes()
    from stamp_app_descriptor import IMAGE, OFFSET, image_name, stamp
    if stamp(app) != app:
        raise Failure('the firmware image is missing its stamped DriveLink app descriptor')
    named = image_name(app[OFFSET + IMAGE.start:OFFSET + IMAGE.stop])
    if named != image.name:
        raise Failure(f'the app descriptor names the {named!r} image, expected {image.name!r}')
    elf = build / f'{image.project}.elf'
    if hashlib.sha256(elf.read_bytes()).digest() != app[176:208]:
        raise Failure('the firmware image descriptor and ELF SHA-256 disagree')
    app_version, project, idf = app_desc(app)
    if project != image.project:
        raise Failure(f'the app image is {project!r}, expected {image.project!r}')
    if app_version != full:
        raise Failure(f'the app image reports {app_version!r} but this checkout is {full!r}; '
                      'reconfigure and rebuild (idf.py reconfigure build)')
    slot = app_slot((build / 'partition_table/partition-table.bin').read_bytes())
    share = check_size(len(app), slot)
    say(f'firmware {full}, image {image.name} ({chip}, ESP-IDF {idf}); '
        f'app {len(app)} bytes, {share:.0f} % of the {slot:#x} slot (limit {SLOT_PERCENT} %)')
    package = Package(out_root, full, image.name)
    for offset, path in layout:
        package.add(build / path, *image.parts[path], offset)
    package.add_symbols(elf, 'drivelink.elf')
    merge(package.folder, chip, settings, layout, build, out_root / f'merge_bin-{image.name}.log')
    package.add(package.folder / MERGED, MERGED, 'merged', 0)
    package.text('flash_args.json', json.dumps({
        'version': full, 'image': image.name, 'chip': chip, 'idf': idf,
        'flash_settings': settings,
        'flash_files': {f'{offset:#x}': image.parts[path][0] for offset, path in layout},
        'merged': {'offset': '0x0', 'file': MERGED}}, indent=2) + '\n')
    package.text('README.txt', readme(full, idf, chip, settings, layout, image))
    return package.finish(NOTICES, **image.record)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--image', choices=[*s3_images.IMAGES, *AUX_IMAGES], default='generic',
                        help='the image the build is (default generic)')
    parser.add_argument('--build', type=Path, help="the build directory (default: the image's)")
    parser.add_argument('--out', type=Path, help='default: build/firmware, for an aux image build/firmware-s3aux')
    args = parser.parse_args(argv)
    image = aux_image(args.image) if args.image in AUX_IMAGES else main_image(args.image)
    try:
        try:
            import esptool  # noqa: F401  (only whether it is there)
        except ImportError as error:
            raise Unavailable('esptool not importable: run in the exported ESP-IDF environment') from error
        build_package(image, (args.build or image.build).resolve(), (args.out or ROOT / image.out).resolve(),
                      version.full(),
                      None if image.is_aux else lambda header, settings: check_build(args.image, header, settings))
    except Unavailable as error:
        print(f'package_fw: unavailable: {error}', file=sys.stderr)
        return 2
    except (Failure, OSError, KeyError, ValueError, subprocess.SubprocessError) as error:
        print(f'package_fw: failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
