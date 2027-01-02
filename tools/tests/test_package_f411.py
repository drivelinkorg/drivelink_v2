"""Hardware-free checks of the F411 packages and of the rule on USB IDs (no Arm toolchain)."""
import contextlib
import hashlib
import io
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
from _firmware import COMMIT, check_package
import bench_fw
import firmware_package
import package_f411
from package_common import Failure
import stamp_h723_descriptor as stamper
from validation import config, workspace

ROOT = Path(__file__).resolve().parents[2]
VERSION = '0.5.0+gabc1234'


def binary(name, board, elf, version=VERSION):
    desc = stamper.MAGIC + bytes([stamper.FORMAT, stamper.STM32F411]) + struct.pack('<HI', board, 0x12345678)
    desc += version.encode().ljust(32, b'\0') + bytes(40) + name.encode().ljust(16, b'\0')
    return stamper.stamp(bytes(0x198) + desc + name.encode(), elf, stamper.STM32F411, name.encode())


def fake_build(root, **changes):
    """The normal builds of the three images. `changes`: {app image name: binary()'s other arguments}."""
    for image in package_f411.IMAGES:
        folder = root / image.folder
        folder.mkdir(parents=True, exist_ok=True)
        board = 5 if image.bus == 'spi' else 6
        for stem, name in (('app', image.name), (f'boot_{image.bus}', f'f411_boot_{image.bus}')):
            elf = b'\x7fELF' + name.encode()
            data = binary(**{**dict(name=name, board=board, elf=elf), **changes.get(name, {})})
            (folder / f'drivelink_f411_{stem}.elf').write_bytes(elf)
            (folder / f'drivelink_f411_{stem}.bin').write_bytes(data)
            if stem == 'app':
                (folder / 'drivelink_f411_app.bin.mode').write_text(
                    f'{image.mode}\n{hashlib.sha256(data).hexdigest()}\n', encoding='utf-8')


class PackageTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.build, self.out = Path(folder.name) / 'build', Path(folder.name) / 'out'
        for name, value in (('full', VERSION), ('commit', COMMIT)):
            patch = mock.patch.object(package_f411.version, name, return_value=value)
            patch.start()
            self.addCleanup(patch.stop)

    def run_main(self):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
            code = package_f411.main(['--build', str(self.build), '--out', str(self.out)])
        return code, err.getvalue()

    def test_a_package_for_each_image(self):
        fake_build(self.build)
        self.assertEqual(self.run_main(), (0, ''))
        buses = {'f411_spi': {'type': 'spi'}, 'f411_i2c': {'type': 'i2c', 'clock_hz': 400000},
                 'f411_i2c_100khz': {'type': 'i2c', 'clock_hz': 100000}}
        for name, bus in buses.items():
            with self.subTest(image=name):
                folder = self.out / f'drivelink-firmware-{VERSION}-{name}'
                record = check_package(self, folder, {
                    'drivelink-f411-bootloader.bin', 'drivelink-f411-app.bin', 'drivelink-f411-record.bin'},
                    {'drivelink-f411-app.elf': b'\x7fELF' + name.encode(),
                     'drivelink-f411-bootloader.elf': f'\x7fELFf411_boot_{bus["type"]}'.encode()})
                self.assertEqual([(file['role'], file['address']) for file in record['files']],
                                 [('bootloader', '0x08000000'), ('app', '0x0800c000'), ('record', '0x08008000')])
                self.assertEqual((record['target']['bus'], record['target']['image']), (bus, name))
                self.assertEqual(record['methods'], ['dfu', 'aux_update', 'aux_recover'])
                self.assertIn('1209:000f', record['public']['reason'])
                # The record that the bench tool writes for the same app.
                self.assertEqual((folder / 'drivelink-f411-record.bin').read_bytes(),
                                 bench_fw.f411_record((folder / 'drivelink-f411-app.bin').read_bytes()))

    def test_refusals(self):
        cases = {
            'another version': (dict(f411_spi=dict(version='0.5.0+gdef5678')), 'reports'),
            'an app for another bus': (dict(f411_spi=dict(name='f411_i2c')), 'name the f411_spi image'),
            'another board': (dict(f411_i2c=dict(board=5)), 'board 6'),
            'another ELF': (dict(f411_boot_spi=dict(elf=b'\x7fELFother')), 'bootloader ELF SHA-256 disagree'),
        }
        for name, (changes, message) in cases.items():
            with self.subTest(name):
                shutil.rmtree(self.build, ignore_errors=True)
                fake_build(self.build, **changes)
                code, err = self.run_main()
                self.assertEqual(code, 1)
                self.assertIn(message, err)

    def test_a_bench_image_is_refused(self):
        fake_build(self.build)
        mode = self.build / 'drivelink_f411_app.bin.mode'
        mode.write_text(mode.read_text(encoding='utf-8').replace('off', 'hang'), encoding='utf-8')
        code, err = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn('normal app', err)

    def test_an_image_past_its_region_is_refused(self):
        fake_build(self.build)
        (self.build / 'drivelink_f411_boot_spi.bin').write_bytes(bytes(32769))
        code, err = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn('its region holds 32768', err)

    def test_a_missing_build_is_unavailable(self):
        code, err = self.run_main()
        self.assertEqual(code, 2)
        self.assertIn('aux-f411', err)


def cmake():
    try:
        return shutil.which('cmake') or str(workspace.qt_cmake())
    except config.Unavailable:
        return None


class UsbIdentityTest(unittest.TestCase):
    """The two places of the rule: the package record and a release build."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.header = Path(folder.name) / 'usb_identity.h'

    def write(self, vid, pid):
        self.header.write_text(f'#define DRIVELINK_USB_VID {vid}\n#define DRIVELINK_USB_PID {pid}\n', encoding='utf-8')

    def build(self):
        script = self.header.with_name('check.cmake')
        script.write_text(f'include("{(ROOT / "cmake/DriveLinkUsbIdentity.cmake").as_posix()}")\n'
                          f'drivelink_require_assigned_usb_id("{self.header.as_posix()}")\n', encoding='utf-8')
        done = subprocess.run([cmake(), '-P', str(script)], capture_output=True, text=True)
        return done.returncode, ' '.join(done.stderr.split())

    @unittest.skipUnless(cmake() or config.CI, 'needs CMake')
    def test_ids_reserved_for_testing_are_refused(self):
        for vid, pid, refused in (('0x1209', '0x0001', True), ('0x1209', '0x000F', True), ('0x1209', '0x0010', True),
                                  ('0x1209', '0x0011', False), ('0x1209', '0xD21E', False), ('0x0483', '0x0010', False)):
            with self.subTest(vid=vid, pid=pid):
                self.write(vid, pid)
                self.assertEqual(firmware_package.usb_reason(self.header) is not None, refused)
                code, error = self.build()
                self.assertEqual(code != 0, refused, error)
                if refused:
                    self.assertIn('requires an assigned USB PID', error)

    def test_a_header_without_an_id_is_an_error(self):
        self.header.write_text('#define DRIVELINK_USB_VID 0x1209\n', encoding='utf-8')
        with self.assertRaises(Failure):
            firmware_package.usb_reason(self.header)

    def test_both_boards_still_have_testing_ids(self):
        # When an assigned ID arrives, the packages become public: distribution DU14 then changes this test.
        for target in ('firmware/targets/stm32h723', 'aux_controller/targets/stm32f411'):
            self.assertIsNotNone(firmware_package.usb_reason(ROOT / target / 'config/usb_identity.h'), target)


if __name__ == '__main__':
    unittest.main()
