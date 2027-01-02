"""Made-up builds and a signer for the tests of the channel tools."""
import json
import os
from pathlib import Path
import sys
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import channel_index
import channel_write
import ed25519
import package_record
import s3_images

COMMIT = 'abc1234' + 33 * '0'
VERSION = '0.3.3-main.3000+gabc1234'


class TestSigner:
    """Signs with a published test key, without OpenSSL."""
    __test__ = False

    def __init__(self, key='main'):
        self._secret = channel_index.SECRETS[key]
        self.public = ed25519.public_key(self._secret)

    def sign(self, message):
        return ed25519.sign(self._secret, message)


def entry(count, channel='main'):
    """A version of a channel, with addresses."""
    sha = f'{count:07x}'
    full = f'0.3.3-main.{count}+g{sha}' if channel == 'main' else f'0.3.{count}'
    return channel_index.vector_entry(full, sha + 33 * '0')


def build(folder, full=VERSION, commit=COMMIT):
    """The artifacts of a CI run with every package of a version, each a few bytes long."""
    folder = Path(folder)
    with mock.patch.dict(os.environ, {'DRIVELINK_COMMIT': commit}):
        for image in [*(s3_images.name(image) for image in s3_images.IMAGES), 'stm32h723']:
            app = folder / 'app.bin'
            app.parent.mkdir(parents=True, exist_ok=True)
            app.write_bytes(f'the app of {image}'.encode())
            merged = folder / 'drivelink-merged.bin'
            merged.write_bytes(f'all of {image}'.encode())
            s3 = image.startswith('esp32s3')
            record = package_record.firmware(
                full, image=image, role='main', mcu_name='esp32s3' if s3 else 'stm32h723',
                boards=['esp32s3_devkit' if s3 else 'weact_mini_stm32h723'], description='A test', methods=['ota'],
                files=[package_record.file_entry(app, 'app', 0x20000),
                       *([package_record.file_entry(merged, 'merged', 0)] if s3 else [])], not_public=None if s3 else 'a test ID')
            place = folder / ('drivelink-firmware' if s3 else 'drivelink-firmware-stm32')
            place.mkdir(exist_ok=True)
            with zipfile.ZipFile(place / f'drivelink-firmware-{full}-{image}.zip', 'w') as archive:
                archive.writestr('package.json', json.dumps(record))
                for file in record['files']:
                    archive.write(folder / file['name'], file['name'])
            (place / f'drivelink-symbols-{full}-{image}.zip').write_bytes(f'symbols of {image}'.encode())
            app.unlink()
            merged.unlink()
        for name in channel_write.deb_names(full):
            release, arch = name.rsplit('~ubuntu', 1)[1].removesuffix('.deb').split('_')
            kind = f'ros-{name.split("-")[1]}' if name.startswith('ros-') else release
            path = folder / f'drivelink-debs-{kind}-{arch}' / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(name.encode())
        for release, arch in [('24.04', 'amd64'), ('24.04', 'arm64'), ('26.04', 'amd64'), ('26.04', 'arm64')]:
            place = folder / f'drivelink-debs-{release}-{arch}'
            package_record.write_app(place, full, sorted(place.glob('*.deb')), 'deb', system='ubuntu',
                                     release=release, arch=arch)
        place = folder / 'drivelink-windows-installer'
        place.mkdir()
        setup = place / f'DriveLink-{full}-setup.exe'
        setup.write_bytes(b'the installer')
        package_record.write_app(place, full, [setup], 'installer', system='windows')
    return folder
