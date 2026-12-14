#!/usr/bin/env python3
"""The ESP32-S3 firmware images and what each one's configuration must say.

Each image is `sdkconfig.defaults` plus at most one fragment in
`firmware/targets/esp32s3/`. `check` reads a build's generated
`config/sdkconfig.h` and fails unless the image's settings came through: the
4 MB flash setting, XiP (with instruction fetch and rodata in PSRAM) exactly
for the XiP images, the PSRAM mode, PSRAM optional only for generic, and the
image name that the app descriptor and GET_INFO carry.

    python tools/s3_images.py check <image> <build>/config/sdkconfig.h
    python tools/s3_images.py fresh <image>

`fresh` deletes an XiP image's `build_<image>/sdkconfig` so its next build
starts again from the defaults and its fragment; ESP-IDF otherwise keeps the
settings already in that file.
"""
import argparse
import re
import sys
from pathlib import Path

# image -> the fragment added after sdkconfig.defaults (None: the base alone)
IMAGES = {
    'generic': None,
    'r8-xip': 'sdkconfig.r8-xip',
    'r2-xip': 'sdkconfig.r2-xip',
}

# image -> its name in the app descriptor and GET_INFO (CONFIG_DRIVELINK_IMAGE_NAME)
NAMES = {
    'generic': 'esp32s3',
    'r8-xip': 'esp32s3-r8-xip',
    'r2-xip': 'esp32s3-r2-xip',
}

_XIP = ('SPIRAM_XIP_FROM_PSRAM', 'SPIRAM_FETCH_INSTRUCTIONS', 'SPIRAM_RODATA')

TARGET = Path(__file__).resolve().parents[1] / 'firmware' / 'targets' / 'esp32s3'

STALE_HINT = ('a build configured before these settings changed keeps its old sdkconfig: delete '
              'firmware/targets/esp32s3/sdkconfig (generic) or build_<image>/sdkconfig and build again')


def defaults(image):
    """The SDKCONFIG_DEFAULTS value (relative to the S3 target) for an image."""
    fragment = IMAGES[image]
    return 'sdkconfig.defaults' + (f';{fragment}' if fragment else '')


def expected(image):
    """{CONFIG_ option without the prefix: on} that the image's header must show."""
    xip = image != 'generic'
    want = {'SPIRAM': True, 'ESPTOOLPY_FLASHSIZE_4MB': True, 'ESPTOOLPY_FLASHSIZE_16MB': False,
            'SPIRAM_IGNORE_NOTFOUND': not xip,
            'SPIRAM_MODE_OCT': image != 'r2-xip', 'SPIRAM_MODE_QUAD': image == 'r2-xip',
            # Off so the app keeps the flash size the bootloader set, which lets
            # a board on the old 16 MB table still reach ota_1 at 0x420000.
            'SPI_FLASH_SIZE_OVERRIDE': False,
            # firmware/CLAUDE.md: PSRAM is never part of the general heap.
            'SPIRAM_USE_MALLOC': False}
    want.update({option: xip for option in _XIP})
    return want


def enabled(content, option):
    return bool(re.search(r'^\s*#\s*define\s+CONFIG_' + option + r'\s+1\b', content, re.MULTILINE))


def image_name(content):
    """CONFIG_DRIVELINK_IMAGE_NAME in a generated sdkconfig.h, or None."""
    found = re.search(r'^\s*#\s*define\s+CONFIG_DRIVELINK_IMAGE_NAME\s+"([^"]*)"', content, re.MULTILINE)
    return found.group(1) if found else None


def problems(image, content):
    """The settings in a generated sdkconfig.h that differ from the image's."""
    found = [f'CONFIG_{option} must be {"on" if on else "off"} for {image}'
             for option, on in expected(image).items() if enabled(content, option) != on]
    if image_name(content) != NAMES[image]:
        found.append(f'CONFIG_DRIVELINK_IMAGE_NAME must be "{NAMES[image]}" for {image}')
    return found


def check(image, header):
    header = Path(header)
    found = problems(image, header.read_text(encoding='utf-8'))
    if found:
        raise SystemExit(f'{header}: ' + '; '.join(found) + f' ({STALE_HINT})')
    print(f'{header}: the {image} image settings are on')


def fresh(image, target=TARGET):
    """Delete an XiP image's build_<image>/sdkconfig; generic keeps the repo's sdkconfig."""
    if IMAGES[image] is None:
        return
    (Path(target) / f'build_{image}' / 'sdkconfig').unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    cmd = sub.add_parser('check', help="verify a build's generated sdkconfig.h against its image")
    cmd.add_argument('image', choices=IMAGES)
    cmd.add_argument('header', help='<build>/config/sdkconfig.h')
    cmd = sub.add_parser('fresh', help="delete an XiP image's build_<image>/sdkconfig before a build")
    cmd.add_argument('image', choices=IMAGES)
    args = parser.parse_args(argv)
    if args.command == 'fresh':
        fresh(args.image)
    else:
        check(args.image, args.header)
    return 0


if __name__ == '__main__':
    sys.exit(main())
