"""Hardware-free checks of the H723 firmware package (no Arm toolchain)."""
import hashlib
import io
import json
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
from _firmware import COMMIT, check_package
import firmware_package
import package_h723
from package_common import Failure
import stamp_h723_descriptor as stamper

VERSION = '0.5.0+gabc1234'
ELF = b'\x7fELF' + bytes(range(60))


def app(version=VERSION, board=4, elf=ELF, stamped=True):
    desc = stamper.MAGIC + bytes([stamper.FORMAT, stamper.STM32H723]) + struct.pack('<HI', board, 0x12345678)
    desc += version.encode().ljust(32, b'\0') + bytes(40) + stamper.IMAGE_NAME.ljust(16, b'\0')
    image = bytes(0x2CC) + desc + b'\xAA' * 64
    return stamper.stamp(image, elf) if stamped else image


def loader_image(boot_abi=1):
    """A loader image with its descriptor at 0x400."""
    return bytes(0x400) + package_h723.LOADER_MAGIC + bytes((1, boot_abi, 0, 0)) + b'\x01' * 64


class BuildDir:
    """A fake normal H723 build directory."""

    def __init__(self, root, *, image=None, mode='off', loader=None):
        self.path = Path(root) / 'build'
        self.path.mkdir()
        image = app() if image is None else image
        (self.path / 'drivelink_h723_app.bin').write_bytes(image)
        (self.path / 'drivelink_h723_app.elf').write_bytes(ELF)
        (self.path / 'drivelink_h723_loader.bin').write_bytes(loader_image() if loader is None else loader)
        (self.path / 'drivelink_h723_loader.elf').write_bytes(b'\x7fELFloader')
        (self.path / 'drivelink_h723_app.bin.mode').write_text(
            f'{mode}\n{hashlib.sha256(image).hexdigest()}\n', encoding='utf-8')


class DescriptorTest(unittest.TestCase):
    def check(self, image, full=VERSION, **names):
        firmware_package.stm32_app(image, ELF, full, **{**dict(mcu=3, board=4, name='stm32h723'), **names})

    def test_the_stamped_app_passes(self):
        self.check(app())

    def test_refuses_bad_descriptors(self):
        cases = {'missing': bytes(5000), 'other board': app(board=5), 'unstamped': app(stamped=False),
                 'twice': app() + app(), 'unterminated version': app(version='x' * 32, stamped=False)}
        for name, image in cases.items():
            with self.subTest(name), self.assertRaises(Failure):
                self.check(image)
        for names, message in ((dict(mcu=2), 'MCU 2'), (dict(name='f411_spi'), 'f411_spi image')):
            with self.subTest(names), self.assertRaisesRegex(Failure, message):
                self.check(app(), **names)


class SlotsTest(unittest.TestCase):
    def test_reads_the_repo_memory_map(self):
        layout = package_h723.slots(json.loads(package_h723.MEMORY_MAP.read_text(encoding='utf-8')))
        self.assertEqual(layout, {'loader': (0x08000000, 131072), 'app': (0x08020000, 917504)})

    def test_reads_the_loader_descriptor_pairing(self):
        mmap = json.loads(package_h723.MEMORY_MAP.read_text(encoding='utf-8'))
        self.assertEqual(package_h723.pairing(mmap), (0x08000400, 1))
        with self.assertRaises(Failure):
            package_h723.pairing({'flash': mmap['flash']})

    def test_refuses_a_broken_map(self):
        for mmap in ({}, {'flash': {'loader': {'origin': '0x08000000'}}}, {'flash': None}):
            with self.subTest(mmap), self.assertRaises(Failure):
                package_h723.slots(mmap)


class PackageTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        patch = mock.patch.object(package_h723.version, 'commit', return_value=COMMIT)
        patch.start()
        self.addCleanup(patch.stop)
        self.root = Path(self.temp.name)
        self.out = self.root / 'out'

    def tearDown(self):
        self.temp.cleanup()

    def test_writes_the_package(self):
        build = BuildDir(self.root)
        out = package_h723.build_package(build.path, self.out, VERSION)
        self.assertEqual(out.name, f'drivelink-firmware-{VERSION}-stm32h723')
        record = check_package(self, out, {'drivelink-h723-loader.bin', 'drivelink-h723-app.bin', 'memory_map.json',
                                           'flash_args.json'},
                               {'drivelink-h723-loader.elf': b'\x7fELFloader', 'drivelink-h723-app.elf': ELF})
        self.assertEqual([(file['role'], file['address']) for file in record['files']],
                         [('loader', '0x08000000'), ('app', '0x08020000')])
        self.assertEqual((record['methods'], record['needs']), (['dfu', 'ota'], {'loader_boot_abi': 1}))
        self.assertIn('1209:0010', record['public']['reason'])
        self.assertEqual((out / 'drivelink-h723-app.bin').read_bytes(), app())
        args = json.loads((out / 'flash_args.json').read_text(encoding='utf-8'))
        self.assertEqual(args['flash_files'], {'0x08000000': 'drivelink-h723-loader.bin',
                                               '0x08020000': 'drivelink-h723-app.bin'})
        self.assertEqual(args['version'], VERSION)
        readme = (out / 'README.txt').read_text(encoding='utf-8')
        for text in ('not\nfor distribution', 'ota-upload drivelink-h723-app.bin',
                     '-w drivelink-h723-app.bin 0x08020000', 'K1', 'boot ABI 1 or later', '0x08000400',
                     '15 blinks'):
            self.assertIn(text, readme)

    def test_a_rerun_replaces_the_package(self):
        build = BuildDir(self.root)
        out = package_h723.build_package(build.path, self.out, VERSION)
        (out / 'stale.txt').write_text('x', encoding='utf-8')
        package_h723.build_package(build.path, self.out, VERSION)
        self.assertFalse((out / 'stale.txt').exists())

    def test_refusals(self):
        cases = {
            'version': (dict(), '0.5.0+gdef5678', 'reports'),
            'bench image': (dict(mode='crash'), VERSION, 'normal app'),
            'oversized loader': (dict(loader=bytes(131073)), VERSION, 'slot holds'),
            'empty loader': (dict(loader=b''), VERSION, 'slot holds'),
            'loader without a descriptor': (dict(loader=b'\x01' * 2048), VERSION, 'no loader descriptor'),
            'loader of another boot ABI': (dict(loader=loader_image(2)), VERSION, 'declares boot ABI 2'),
            'other ELF': (dict(image=app(elf=ELF + b'x')), VERSION, 'disagree'),
        }
        for name, (build_args, full, message) in cases.items():
            with self.subTest(name), tempfile.TemporaryDirectory() as root:
                build = BuildDir(root, **build_args)
                with self.assertRaisesRegex(Failure, message):
                    package_h723.build_package(build.path, Path(root) / 'out', full)

    def test_main_exit_codes(self):
        missing = self.root / 'missing'
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as err:
            self.assertEqual(package_h723.main(['--build', str(missing), '--out', str(self.out)]), 2)
        self.assertIn('unavailable', err.getvalue())
        build = BuildDir(self.root, mode='crash')
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as err:
            self.assertEqual(package_h723.main(['--build', str(build.path), '--out', str(self.out)]), 1)
        self.assertIn('normal app', err.getvalue())


if __name__ == '__main__':
    unittest.main()
