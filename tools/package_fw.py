#!/usr/bin/env python3
"""Package one built ESP32-S3 firmware image.

    python tools/package_fw.py [--image generic|r8-xip|r2-xip] [--build DIR] [--out DIR]

Run it in the exported ESP-IDF environment after `idf.py build` of that image
(validate.py's fw-s3-package check builds and packages all three). The build
defaults to the image's own directory (`firmware/targets/esp32s3/build` for
generic, `build_<image>` for the XiP images). It reads flasher_args.json,
checks that the build's settings are the image's (tools/s3_images.py), that the
app image's embedded version is this checkout's full version, its DriveLink
descriptor names the image and its project name is the firmware's, and that the
app takes at most 75 % of the smallest app slot in the build's partition table
(0x1F0000 in the 4 MB table), then writes
build/firmware/drivelink-firmware-<version>-<name>/, where <name> is the
image's release name (esp32s3, esp32s3-r8-xip, esp32s3-r2-xip):

  drivelink-merged.bin    one image for an erased or new board, flashed at 0x0
  bootloader.bin, partition-table.bin, ota_data_initial.bin, drivelink-app.bin
                          the parts, at the offsets in flash_args.json
  drivelink-app.bin       also the OTA image (drivelink-cli ota-upload / the GUI)
  drivelink.elf           the app's symbols, for decoding a crash backtrace
  flash_args.json, README.txt, LICENSE.txt, NOTICE.txt,
  THIRD_PARTY_NOTICES.txt, SHA256SUMS

and the same files, without a folder, in drivelink-firmware-<version>-<name>.zip
beside it: the release asset.

Exit 0 ok, 1 failure, 2 missing prerequisite. Standard library and esptool
(part of the ESP-IDF environment).
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import zipfile

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import s3_images
import version
from package_common import Failure, Unavailable, run_logged, say

TARGET = ROOT / 'firmware/targets/esp32s3'
PROJECT = 'drivelink_v2'
NOTICES = TARGET / 'notices/THIRD_PARTY_NOTICES.txt'
# Build-relative file -> name in the package.
PARTS = {'bootloader/bootloader.bin': 'bootloader.bin',
         'partition_table/partition-table.bin': 'partition-table.bin',
         'ota_data_initial.bin': 'ota_data_initial.bin',
         f'{PROJECT}.bin': 'drivelink-app.bin'}
MERGED = 'drivelink-merged.bin'
APP_DESC_MAGIC = 0xABCD5432
IMAGE_MAGIC = 0xE9
# Every image is built for the 4 MB table (firmware/targets/esp32s3/README.md, Partitions).
FLASH_SIZE = '4MB'
# An app past this share of its slot fails the package, leaving
# room for the features to come before an OTA update no longer fits.
SLOT_PERCENT = 75
# esp_partition_info_t: magic, type, subtype, offset, size, label[16], flags.
PARTITION_ENTRY = struct.Struct('<2sBBII16sI')
PARTITION_MAGIC = b'\xaa\x50'
PARTITION_MD5_MAGIC = b'\xeb\xeb'
PARTITION_TYPE_APP = 0x00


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


def flash_layout(args):
    """[(offset int, build-relative file)] from flasher_args.json, sorted by offset."""
    files = args.get('flash_files')
    if not isinstance(files, dict) or not files:
        raise Failure('flasher_args.json has no flash_files')
    layout = sorted((int(offset, 16), path) for offset, path in files.items())
    unknown = [path for _, path in layout if path not in PARTS]
    if unknown or len(layout) != len(PARTS):
        raise Failure(f'unexpected flash files {sorted(files.values())}; expected {sorted(PARTS)}')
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


def package_name(full, image):
    """drivelink-firmware-<full version>-<the image's release name>."""
    return f'drivelink-firmware-{full}-{s3_images.name(image)}'


def check_build(image, header, settings):
    """Fail unless the build is the image's: its sdkconfig.h and the flash size."""
    found = s3_images.problems(image, header)
    if found:
        raise Failure(f'the build is not the {image} image: ' + '; '.join(found) +
                      f' ({s3_images.STALE_HINT})')
    if settings.get('flash_size') != FLASH_SIZE:
        raise Failure(f'flasher_args.json has flash size {settings.get("flash_size")!r}, expected {FLASH_SIZE!r}')


def readme(full, idf, chip, settings, layout, image):
    parts = ' '.join(f'{offset:#x} {PARTS[path]}' for offset, path in layout)
    flash = (f'--flash_mode {settings["flash_mode"]} --flash_size {settings["flash_size"]} '
             f'--flash_freq {settings["flash_freq"]}')
    name = {'esp32s3': 'ESP32-S3'}.get(chip, chip.upper())
    return f"""DriveLink firmware {full}, image {s3_images.name(image)}, for the {name} ({settings['flash_size']} flash)
Built with ESP-IDF {idf}.

{s3_images.BOARDS[image]}

New board, or a board to reset: the merged image also overwrites NVS (its
gaps are blank), so the saved layout and parameters are lost:
  esptool.py --chip {chip} -p PORT -b 921600 write_flash {flash} 0x0 {MERGED}

The separate parts keep NVS (the saved layout and parameters):
  esptool.py --chip {chip} -p PORT -b 921600 write_flash {flash} {parts}

Update a running board with OTA instead; it keeps NVS and rolls back on a
failed boot (the board must already run the dual-slot partition table):
  drivelink-cli --endpoint serial://PORT ota-upload drivelink-app.bin
or the GUI's Device page. Update with the same image the board runs: an
image for other PSRAM may not boot, and the board then rolls back.

drivelink.elf decodes a crash backtrace
(xtensa-esp32s3-elf-addr2line -e drivelink.elf ADDRESSES). SHA256SUMS lists
every file's SHA-256.
"""


# Steps

def write_zip(folder, path):
    """The folder's files, without the folder, in a zip (the release asset)."""
    path.unlink(missing_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as archive:
        for file in sorted(folder.iterdir()):
            if file.is_file():
                archive.write(file, file.name)


def merge(out, chip, settings, layout, build, log):
    argv = [sys.executable, '-m', 'esptool', '--chip', chip, 'merge_bin', '-o', out / MERGED,
            '--flash_mode', settings['flash_mode'], '--flash_size', settings['flash_size'],
            '--flash_freq', settings['flash_freq']]
    for offset, path in layout:
        argv += [f'{offset:#x}', build / path]
    run_logged(argv, log)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--image', choices=s3_images.IMAGES, default='generic',
                        help='the image the build is (default generic)')
    parser.add_argument('--build', type=Path, help="the build directory (default: the image's)")
    parser.add_argument('--out', type=Path, default=ROOT / 'build/firmware')
    args = parser.parse_args(argv)
    image = args.image
    build = (args.build or s3_images.build_dir(image, TARGET)).resolve()
    out_root = args.out.resolve()
    try:
        try:
            import esptool  # noqa: F401  (only whether it is there)
        except ImportError as error:
            raise Unavailable('esptool not importable: run in the exported ESP-IDF environment') from error
        flasher = build / 'flasher_args.json'
        if not flasher.is_file():
            raise Unavailable(f'{flasher} missing: build the firmware first (idf.py build)')
        meta = json.loads(flasher.read_text(encoding='utf-8'))
        layout = flash_layout(meta)
        settings = meta['flash_settings']
        chip = meta['extra_esptool_args']['chip']
        check_build(image, (build / 'config/sdkconfig.h').read_text(encoding='utf-8'), settings)
        full = version.full()
        app = (build / f'{PROJECT}.bin').read_bytes()
        from stamp_app_descriptor import IMAGE, OFFSET, image_name, stamp
        if stamp(app) != app:
            raise Failure('the firmware image is missing its stamped DriveLink app descriptor')
        named = image_name(app[OFFSET + IMAGE.start:OFFSET + IMAGE.stop])
        if named != s3_images.name(image):
            raise Failure(f'the app descriptor names the {named!r} image, expected {s3_images.name(image)!r}')
        if hashlib.sha256((build / f'{PROJECT}.elf').read_bytes()).digest() != app[176:208]:
            raise Failure('the firmware image descriptor and ELF SHA-256 disagree')
        app_version, project, idf = app_desc(app)
        if project != PROJECT:
            raise Failure(f'the app image is {project!r}, expected {PROJECT!r}')
        if app_version != full:
            raise Failure(f'the app image reports {app_version!r} but this checkout is {full!r}; '
                          'reconfigure and rebuild (idf.py reconfigure build)')
        slot = app_slot((build / 'partition_table/partition-table.bin').read_bytes())
        share = check_size(len(app), slot)
        say(f'firmware {full}, image {s3_images.name(image)} ({chip}, ESP-IDF {idf}); '
            f'app {len(app)} bytes, {share:.0f} % of the {slot:#x} slot (limit {SLOT_PERCENT} %)')
        out = out_root / package_name(full, image)
        shutil.rmtree(out, ignore_errors=True)
        out.with_name(out.name + '.zip').unlink(missing_ok=True)
        out.mkdir(parents=True)
        for path, name in PARTS.items():
            shutil.copyfile(build / path, out / name)
        shutil.copyfile(build / f'{PROJECT}.elf', out / 'drivelink.elf')
        merge(out, chip, settings, layout, build, out_root / f'merge_bin-{s3_images.name(image)}.log')
        (out / 'flash_args.json').write_text(json.dumps({
            'version': full, 'image': s3_images.name(image), 'chip': chip, 'idf': idf,
            'flash_settings': settings,
            'flash_files': {f'{offset:#x}': PARTS[path] for offset, path in layout},
            'merged': {'offset': '0x0', 'file': MERGED}}, indent=2) + '\n', encoding='utf-8')
        (out / 'README.txt').write_text(readme(full, idf, chip, settings, layout, image),
                                        encoding='utf-8')
        (out / 'LICENSE.txt').write_text((ROOT / 'LICENSE').read_text(encoding='utf-8')
                                         .replace('\r\n', '\n'), encoding='utf-8')
        (out / 'NOTICE.txt').write_text((ROOT / 'NOTICE').read_text(encoding='utf-8')
                                        .replace('\r\n', '\n'), encoding='utf-8')
        (out / 'THIRD_PARTY_NOTICES.txt').write_text(NOTICES.read_text(encoding='utf-8')
                                                     .replace('\r\n', '\n'), encoding='utf-8')
        sums = ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                       for p in sorted(out.iterdir()) if p.is_file())
        (out / 'SHA256SUMS').write_text(sums, encoding='utf-8')
        write_zip(out, out.with_name(out.name + '.zip'))
        merged = (out / MERGED).stat().st_size
        say(f'package: {out} and .zip ({len(list(out.iterdir()))} files, merged image {merged / 1048576:.2f} MiB)')
    except Unavailable as error:
        print(f'package_fw: unavailable: {error}', file=sys.stderr)
        return 2
    except (Failure, OSError, KeyError, ValueError, subprocess.SubprocessError) as error:
        print(f'package_fw: failed: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
