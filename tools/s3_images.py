#!/usr/bin/env python3
"""The ESP32-S3 firmware images and what each one's configuration must say.

Each image is `sdkconfig.defaults` plus at most one fragment in
`firmware/targets/esp32s3/`. `check` reads a build's generated
`config/sdkconfig.h` and fails unless the image's settings came through: the
4 MB flash setting, XiP (with instruction fetch and rodata in PSRAM) exactly
for the XiP images, the PSRAM mode, and PSRAM optional only for generic.

    python tools/s3_images.py check <image> <build>/config/sdkconfig.h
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

_XIP = ('SPIRAM_XIP_FROM_PSRAM', 'SPIRAM_FETCH_INSTRUCTIONS', 'SPIRAM_RODATA')


def defaults(image):
    """The SDKCONFIG_DEFAULTS value (relative to the S3 target) for an image."""
    fragment = IMAGES[image]
    return 'sdkconfig.defaults' + (f';{fragment}' if fragment else '')


def expected(image):
    """{CONFIG_ option without the prefix: on} that the image's header must show."""
    xip = image != 'generic'
    want = {'SPIRAM': True, 'ESPTOOLPY_FLASHSIZE_4MB': True, 'ESPTOOLPY_FLASHSIZE_16MB': False,
            'SPIRAM_IGNORE_NOTFOUND': not xip,
            'SPIRAM_MODE_OCT': image != 'r2-xip', 'SPIRAM_MODE_QUAD': image == 'r2-xip'}
    want.update({option: xip for option in _XIP})
    return want


def enabled(content, option):
    return bool(re.search(r'^\s*#\s*define\s+CONFIG_' + option + r'\s+1\b', content, re.MULTILINE))


def problems(image, content):
    """The settings in a generated sdkconfig.h that differ from the image's."""
    return [f'CONFIG_{option} must be {"on" if on else "off"} for {image}'
            for option, on in expected(image).items() if enabled(content, option) != on]


def check(image, header):
    header = Path(header)
    found = problems(image, header.read_text(encoding='utf-8'))
    if found:
        raise SystemExit(f'{header}: ' + '; '.join(found))
    print(f'{header}: the {image} image settings are on')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    cmd = sub.add_parser('check', help="verify a build's generated sdkconfig.h against its image")
    cmd.add_argument('image', choices=IMAGES)
    cmd.add_argument('header', help='<build>/config/sdkconfig.h')
    args = parser.parse_args(argv)
    check(args.image, args.header)
    return 0


if __name__ == '__main__':
    sys.exit(main())
