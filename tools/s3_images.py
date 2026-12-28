#!/usr/bin/env python3
"""The ESP32-S3 firmware images and what each one's configuration must say.

Each image is `sdkconfig.defaults` plus at most one fragment in
`firmware/targets/esp32s3/`. `check` reads a build's generated
`config/sdkconfig.h` and fails unless the image's settings came through: the
4 MB flash setting, the -Os optimisation level, XiP (with instruction fetch and
rodata in PSRAM) exactly for the XiP images, the PSRAM mode, PSRAM optional only for generic, and the
image name that the app descriptor and GET_INFO carry.

    python tools/s3_images.py check <image> <build>/config/sdkconfig.h
    python tools/s3_images.py paths <build>/<app>.bin
    python tools/s3_images.py fresh <image>
    python tools/s3_images.py names

Each image has a short name (`generic`, `r8-xip`, `r2-xip`) for the tools and
a release name (`esp32s3`, `esp32s3-r8-xip`, `esp32s3-r2-xip`) for its
package, zip and README. `names` prints the release names, one per line.

`fresh` deletes an XiP image's `build_<image>/sdkconfig` so its next build
starts again from the defaults and its fragment; ESP-IDF otherwise keeps the
settings already in that file.

`paths` fails when an app image, also one of the aux or the HIL app, holds the
path of this checkout: its size would depend on the folder it was built in
(issue 429, cmake/DriveLinkSourcePaths.cmake).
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

# image -> its release name (package folder, zip and README), which is also its
# name in the app descriptor and GET_INFO (CONFIG_DRIVELINK_IMAGE_NAME)
NAMES = {
    'generic': 'esp32s3',
    'r8-xip': 'esp32s3-r8-xip',
    'r2-xip': 'esp32s3-r2-xip',
}

# Short module descriptions for the guide's download table.
DESCRIPTIONS = {
    'generic': 'Any ESP32-S3 module with quad flash, with or without PSRAM',
    'r8-xip': 'Modules with octal PSRAM (R8, R16V)',
    'r2-xip': 'Modules with quad PSRAM (R2). Less tested',
}

# image -> the boards it is for, as the package README says it
BOARDS = {
    'generic': ('Runs on any ESP32-S3 module with quad (QIO) flash, with or without PSRAM\n'
                '(N4, N8, N16, N4R2, N8R8, N16R8 and similar). Code runs from flash (no XiP).'),
    'r8-xip': ('For modules with octal PSRAM (R8 and R16V markings, such as N8R8, N16R8 and\n'
               'N16R16VA). Code and read-only data run from PSRAM (XiP). It stops at boot on\n'
               'a board without octal PSRAM; use the esp32s3 image there.'),
    'r2-xip': ('For modules with 2 MB quad PSRAM (R2 markings, such as N4R2, N8R2 and N16R2).\n'
               'Code and read-only data run from PSRAM (XiP). It stops at boot on a board\n'
               'without quad PSRAM; use the esp32s3 image there. Less tested: this image has\n'
               'not run on hardware yet.'),
}

_XIP = ('SPIRAM_XIP_FROM_PSRAM', 'SPIRAM_FETCH_INSTRUCTIONS', 'SPIRAM_RODATA')

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'firmware' / 'targets' / 'esp32s3'

STALE_HINT = ('a build configured before these settings changed keeps its old sdkconfig: delete '
              'firmware/targets/esp32s3/sdkconfig (generic) or build_<image>/sdkconfig and build again')


def defaults(image):
    """The SDKCONFIG_DEFAULTS value (relative to the S3 target) for an image."""
    fragment = IMAGES[image]
    return 'sdkconfig.defaults' + (f';{fragment}' if fragment else '')


def name(image):
    """The release name of an image (`esp32s3-r8-xip` for `r8-xip`)."""
    return NAMES[image]


def build_dir(image, target=TARGET):
    """The image's build directory: `build/` for generic, `build_<image>/` otherwise."""
    return Path(target) / ('build' if IMAGES[image] is None else f'build_{image}')


def expected(image, debug=False):
    """{CONFIG_ option without the prefix: on} that the image's header must show.

    `debug` is bench_fw.py's debug build of the image, the only one at -Og.
    """
    xip = image != 'generic'
    want = {'SPIRAM': True, 'ESPTOOLPY_FLASHSIZE_4MB': True, 'ESPTOOLPY_FLASHSIZE_16MB': False,
            'COMPILER_OPTIMIZATION_SIZE': not debug, 'COMPILER_OPTIMIZATION_DEBUG': debug,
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


def problems(image, content, debug=False):
    """The settings in a generated sdkconfig.h that differ from the image's."""
    found = [f'CONFIG_{option} must be {"on" if on else "off"} for {image}'
             for option, on in expected(image, debug).items() if enabled(content, option) != on]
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
    (build_dir(image, target) / 'sdkconfig').unlink(missing_ok=True)


def checkout_paths(content, root=ROOT):
    """The strings in an app image that start with the path of the checkout, sorted."""
    forms = b'|'.join(re.escape(form.encode()) for form in {str(root), root.as_posix()})
    # Any case: Windows gives a drive letter in either one.
    found = re.findall(rb'(?:' + forms + rb')[/\\\\][\x20-\x7e]*', content, re.IGNORECASE)
    return sorted({text.decode() for text in found})


def check_paths(binary, root=ROOT):
    found = checkout_paths(Path(binary).read_bytes(), root)
    if found:
        raise SystemExit(f'{binary} holds paths of the folder it was built in, so its size depends on that folder '
                         '(cmake/DriveLinkSourcePaths.cmake):\n  ' + '\n  '.join(found))
    print(f'{binary}: no path of the build folder')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    cmd = sub.add_parser('check', help="verify a build's generated sdkconfig.h against its image")
    cmd.add_argument('image', choices=IMAGES)
    cmd.add_argument('header', help='<build>/config/sdkconfig.h')
    cmd = sub.add_parser('fresh', help="delete an XiP image's build_<image>/sdkconfig before a build")
    cmd.add_argument('image', choices=IMAGES)
    cmd = sub.add_parser('paths', help='fail when an app image holds the path of this checkout')
    cmd.add_argument('binary', help='<build>/<app>.bin')
    sub.add_parser('names', help='print the release names of the images, one per line')
    args = parser.parse_args(argv)
    if args.command == 'names':
        print('\n'.join(NAMES[image] for image in IMAGES))
    elif args.command == 'fresh':
        fresh(args.image)
    elif args.command == 'paths':
        check_paths(args.binary)
    else:
        check(args.image, args.header)
    return 0


if __name__ == '__main__':
    sys.exit(main())
