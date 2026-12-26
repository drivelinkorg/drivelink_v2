"""Hardware-free checks of the firmware packaging (no IDF, no esptool)."""
import contextlib
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package_fw
from package_common import Failure
import s3_images


def image(version='0.1.0+gabc1234', project='drivelink_v2', idf='v5.5.2', magic=0xABCD5432):
    header = bytes([0xE9]) + bytes(23) + bytes(8)  # image header, first segment header
    desc = struct.pack('<IIII', magic, 0, 0, 0)
    desc += version.encode().ljust(32, b'\0') + project.encode().ljust(32, b'\0')
    desc += b'12:00:00'.ljust(16, b'\0') + b'Nov 19 2026'.ljust(16, b'\0') + idf.encode().ljust(32, b'\0')
    return header + desc + bytes(64)


def table(*parts):
    """A binary partition table: (type, subtype, offset, size, label) entries, the MD5 entry, blank flash."""
    data = b''.join(struct.pack('<2sBBII16sI', b'\xaa\x50', kind, sub, offset, size, label.encode(), 0)
                    for kind, sub, offset, size, label in parts)
    data += b'\xeb\xeb' + b'\xff' * 14 + bytes(16)
    return data + b'\xff' * (0xC00 - len(data))


# The 4 MB table of firmware/targets/esp32s3/partitions.csv.
TABLE_4MB = table((1, 2, 0x9000, 0x6000, 'nvs'), (1, 0, 0xF000, 0x2000, 'otadata'),
                  (1, 1, 0x11000, 0x1000, 'phy_init'), (0, 0x10, 0x20000, 0x1F0000, 'ota_0'),
                  (0, 0x11, 0x210000, 0x1F0000, 'ota_1'))

FLASHER = {'flash_files': {'0x0': 'bootloader/bootloader.bin', '0x20000': 'drivelink_v2.bin',
                           '0x8000': 'partition_table/partition-table.bin', '0xf000': 'ota_data_initial.bin'}}


class AppDescTest(unittest.TestCase):
    def test_fields(self):
        self.assertEqual(package_fw.app_desc(image()), ('0.1.0+gabc1234', 'drivelink_v2', 'v5.5.2'))

    def test_a_full_length_version_has_no_terminator(self):
        self.assertEqual(package_fw.app_desc(image(version='x' * 32))[0], 'x' * 32)

    def test_not_an_image(self):
        for data in (b'', bytes(200), image(magic=0x12345678)):
            with self.assertRaises(Failure):
                package_fw.app_desc(data)


class LayoutTest(unittest.TestCase):
    def test_sorted_by_offset(self):
        self.assertEqual([offset for offset, _ in package_fw.flash_layout(FLASHER)],
                         [0x0, 0x8000, 0xf000, 0x20000])

    def test_unexpected_or_missing_files_fail(self):
        extra = {'flash_files': dict(FLASHER['flash_files'], **{'0x420000': 'other.bin'})}
        missing = {'flash_files': {'0x0': 'bootloader/bootloader.bin'}}
        for args in (extra, missing, {}, {'flash_files': {}}):
            with self.assertRaises(Failure):
                package_fw.flash_layout(args)


SETTINGS = {'flash_mode': 'dio', 'flash_size': '4MB', 'flash_freq': '80m'}

# A generated sdkconfig.h with exactly the image's settings on.
HEADERS = {image: ''.join(f'#define CONFIG_{option} 1\n' for option, on in s3_images.expected(image).items() if on)
           + f'#define CONFIG_DRIVELINK_IMAGE_NAME "{s3_images.NAMES[image]}"\n'
           for image in s3_images.IMAGES}


class ReadmeTest(unittest.TestCase):
    def test_commands_name_the_package_files(self):
        text = package_fw.readme('0.1.0', 'v5.5.2', 'esp32s3', SETTINGS, package_fw.flash_layout(FLASHER), 'generic')
        self.assertIn('DriveLink firmware 0.1.0, image esp32s3, for the ESP32-S3 (4MB flash)', text)
        self.assertIn('--flash_size 4MB', text)
        self.assertIn('0x0 drivelink-merged.bin', text)
        self.assertIn('0x0 bootloader.bin 0x8000 partition-table.bin 0xf000 ota_data_initial.bin '
                      '0x20000 drivelink-app.bin', text)
        self.assertIn('ota-upload drivelink-app.bin', text)
        self.assertIn('overwrites NVS', text)

    def test_each_image_names_itself_and_its_boards(self):
        for image, name in (('generic', 'esp32s3'), ('r8-xip', 'esp32s3-r8-xip'), ('r2-xip', 'esp32s3-r2-xip')):
            with self.subTest(image=image):
                text = package_fw.readme('0.1.0', 'v5.5.2', 'esp32s3', SETTINGS,
                                         package_fw.flash_layout(FLASHER), image)
                self.assertIn(f'image {name}, for the ESP32-S3', text)
                self.assertIn(s3_images.BOARDS[image], text)
                self.assertIn('Update with the same image the board runs', text)
        self.assertIn('octal PSRAM', s3_images.BOARDS['r8-xip'])
        self.assertIn('quad PSRAM', s3_images.BOARDS['r2-xip'])
        self.assertIn('Less tested', s3_images.BOARDS['r2-xip'])

    def test_package_name_keeps_the_full_version_and_names_the_image(self):
        self.assertEqual(package_fw.package_name('0.1.0+gabc1234.dirty', 'generic'),
                         'drivelink-firmware-0.1.0+gabc1234.dirty-esp32s3')
        self.assertEqual(package_fw.package_name('0.4.0', 'r8-xip'), 'drivelink-firmware-0.4.0-esp32s3-r8-xip')
        self.assertEqual(package_fw.package_name('0.4.0', 'r2-xip'), 'drivelink-firmware-0.4.0-esp32s3-r2-xip')


class CheckBuildTest(unittest.TestCase):
    def test_each_image_s_own_build_passes(self):
        for image in s3_images.IMAGES:
            package_fw.check_build(image, HEADERS[image], SETTINGS)

    def test_another_image_s_build_fails(self):
        for image in s3_images.IMAGES:
            for other in s3_images.IMAGES:
                if other != image:
                    with self.subTest(image=image, build=other), self.assertRaisesRegex(Failure, image):
                        package_fw.check_build(image, HEADERS[other], SETTINGS)

    def test_a_flash_size_other_than_4mb_fails(self):
        with self.assertRaisesRegex(Failure, '16MB'):
            package_fw.check_build('generic', HEADERS['generic'], dict(SETTINGS, flash_size='16MB'))


def fake_build(build, which, partitions=TABLE_4MB, name=None):
    """The files package_fw reads from a build of the image `which`."""
    (build / 'bootloader').mkdir(parents=True)
    (build / 'partition_table').mkdir()
    (build / 'config').mkdir()
    (build / 'config/sdkconfig.h').write_text(HEADERS[which], encoding='utf-8')
    (build / 'flasher_args.json').write_text(json.dumps({
        'flash_settings': SETTINGS, 'extra_esptool_args': {'chip': 'esp32s3'},
        'flash_files': FLASHER['flash_files']}), encoding='utf-8')
    elf = f'elf of {which}'.encode()
    app = bytearray(image(version='0.4.0'))
    app[176:208] = hashlib.sha256(elf).digest()
    app.extend(bytes(max(0, 392 - len(app))))
    app[376:392] = (name or s3_images.name(which)).encode().ljust(16, b'\0')  # the DriveLink descriptor's image
    (build / 'drivelink_v2.elf').write_bytes(elf)
    (build / 'drivelink_v2.bin').write_bytes(bytes(app))
    (build / 'partition_table/partition-table.bin').write_bytes(partitions)
    for path in ('bootloader/bootloader.bin', 'ota_data_initial.bin'):
        (build / path).write_bytes(f'{path} of {which}'.encode())


class SizeCheckTest(unittest.TestCase):
    """design §9: an app past 75 % of its slot fails the package."""

    def test_the_4mb_table_has_0x1f0000_app_slots(self):
        self.assertEqual(package_fw.app_slot(TABLE_4MB), 0x1F0000)

    def test_the_fake_4mb_table_is_the_target_s_partitions_csv(self):
        csv = (package_fw.TARGET / 'partitions.csv').read_text(encoding='utf-8')
        rows = [[field.strip() for field in line.split(',')] for line in csv.splitlines()
                if line.strip() and not line.startswith('#')]
        apps = [(row[0], int(row[3], 16), int(row[4], 16)) for row in rows if row[1] == 'app']
        self.assertEqual(apps, [('ota_0', 0x20000, 0x1F0000), ('ota_1', 0x210000, 0x1F0000)])
        self.assertEqual([row[0] for row in rows], ['nvs', 'otadata', 'phy_init', 'ota_0', 'ota_1'])

    def test_a_table_without_its_md5_entry_ends_at_blank_flash(self):
        no_md5 = TABLE_4MB[:5 * 32] + b'\xff' * (0xC00 - 5 * 32)
        self.assertEqual(package_fw.app_slot(no_md5), 0x1F0000)

    def test_an_empty_app_partition_fails(self):
        with self.assertRaisesRegex(Failure, 'empty app partition'):
            package_fw.app_slot(table((0, 0x10, 0x20000, 0, 'ota_0')))

    def test_the_smallest_app_slot_counts(self):
        self.assertEqual(package_fw.app_slot(table((0, 0, 0x10000, 0x300000, 'factory'),
                                                   (0, 0x10, 0x310000, 0x80000, 'ota_0'))), 0x80000)

    def test_a_table_without_an_app_or_without_entries_fails(self):
        with self.assertRaisesRegex(Failure, 'no app partition'):
            package_fw.app_slot(table((1, 2, 0x9000, 0x6000, 'nvs')))
        with self.assertRaisesRegex(Failure, 'no entry magic'):
            package_fw.app_slot(b'partition_table/partition-table.bin of generic' + bytes(32))

    def test_up_to_75_percent_passes(self):
        limit = 0x1F0000 * 3 // 4
        self.assertEqual(package_fw.check_size(limit, 0x1F0000), 75)
        self.assertAlmostEqual(package_fw.check_size(0x81350, 0x1F0000), 26.05, places=2)

    def test_past_75_percent_fails(self):
        limit = 0x1F0000 * 3 // 4
        with self.assertRaisesRegex(Failure, r'is 1523713 bytes, 75\.00 % of its 0x1f0000 slot and '
                                    r"1 bytes over the size check's 75 % \(1523712 bytes\)"):
            package_fw.check_size(limit + 1, 0x1F0000)
        with self.assertRaisesRegex(Failure, r'100\.00 %'):
            package_fw.check_size(0x1F0000, 0x1F0000)


def fake_merge(out, chip, settings, layout, build, log):
    (out / package_fw.MERGED).write_bytes(b'merged ' + b' '.join((build / path).read_bytes() for _, path in layout))


class PackageRunTest(unittest.TestCase):
    """main() for every image on a fake build: names, flash settings, SHA256SUMS, the zip."""

    def run_main(self, argv, merge=fake_merge):
        with mock.patch.dict(sys.modules, {'esptool': mock.Mock()}), \
                mock.patch.object(package_fw, 'merge', merge), \
                mock.patch.object(package_fw.version, 'full', return_value='0.4.0'), \
                mock.patch('stamp_app_descriptor.stamp', side_effect=lambda data: data), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
            code = package_fw.main(argv)
        return code, err.getvalue()

    def test_three_images_make_three_complete_packages_and_zips(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            out = tmp / 'out'
            for image in s3_images.IMAGES:
                build = tmp / f'build_{image}'
                fake_build(build, image)
                code, err = self.run_main(['--image', image, '--build', str(build), '--out', str(out)])
                self.assertEqual(code, 0, err)
            names = ['esp32s3', 'esp32s3-r8-xip', 'esp32s3-r2-xip']
            self.assertEqual(sorted(p.name for p in out.iterdir() if not p.name.endswith('.log')),
                             sorted([f'drivelink-firmware-0.4.0-{n}' for n in names] +
                                    [f'drivelink-firmware-0.4.0-{n}.zip' for n in names]))
            expected_files = {'drivelink-merged.bin', 'bootloader.bin', 'partition-table.bin', 'ota_data_initial.bin',
                              'drivelink-app.bin', 'drivelink.elf', 'flash_args.json', 'README.txt', 'LICENSE.txt',
                              'NOTICE.txt', 'THIRD_PARTY_NOTICES.txt', 'SHA256SUMS'}
            for image, name in zip(s3_images.IMAGES, names, strict=True):
                with self.subTest(image=image):
                    folder = out / f'drivelink-firmware-0.4.0-{name}'
                    self.assertEqual({p.name for p in folder.iterdir()}, expected_files)
                    args = json.loads((folder / 'flash_args.json').read_text(encoding='utf-8'))
                    self.assertEqual((args['version'], args['image'], args['chip']), ('0.4.0', name, 'esp32s3'))
                    self.assertEqual(args['flash_settings'], SETTINGS)
                    self.assertEqual(args['flash_files']['0x20000'], 'drivelink-app.bin')
                    self.assertEqual((folder / 'drivelink.elf').read_bytes(), f'elf of {image}'.encode())
                    self.assertIn(f'image {name},', (folder / 'README.txt').read_text(encoding='utf-8'))
                    sums = dict(reversed(line.split('  ')) for line in
                                (folder / 'SHA256SUMS').read_text(encoding='utf-8').splitlines())
                    self.assertEqual(set(sums), expected_files - {'SHA256SUMS'})
                    for file, digest in sums.items():
                        self.assertEqual(hashlib.sha256((folder / file).read_bytes()).hexdigest(), digest, file)
                    with zipfile.ZipFile(out / f'drivelink-firmware-0.4.0-{name}.zip') as archive:
                        self.assertEqual(set(archive.namelist()), expected_files)
                        for file in expected_files:
                            self.assertEqual(archive.read(file), (folder / file).read_bytes(), file)

    def test_a_failed_run_leaves_no_zip_of_an_earlier_run(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            build, out = tmp / 'build', tmp / 'out'
            fake_build(build, 'generic')
            self.assertEqual(self.run_main(['--build', str(build), '--out', str(out)])[0], 0)
            code, err = self.run_main(['--build', str(build), '--out', str(out)],
                                      merge=mock.Mock(side_effect=Failure('merge failed')))
            self.assertEqual(code, 1, err)
            self.assertFalse((out / 'drivelink-firmware-0.4.0-esp32s3.zip').exists())

    def test_a_build_of_another_image_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            fake_build(build, 'generic')
            code, err = self.run_main(['--image', 'r8-xip', '--build', str(build), '--out', str(Path(tmp) / 'out')])
            self.assertEqual(code, 1)
            self.assertIn('not the r8-xip image', err)
            self.assertFalse((Path(tmp) / 'out').exists())

    def test_an_app_naming_another_image_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp) / 'build'
            fake_build(build, 'generic', name='esp32s3-r8-xip')
            code, err = self.run_main(['--build', str(build), '--out', str(Path(tmp) / 'out')])
            self.assertEqual(code, 1)
            self.assertIn("names the 'esp32s3-r8-xip' image", err)
            self.assertFalse((Path(tmp) / 'out').exists())

    def test_an_app_past_75_percent_of_its_slot_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            build, out = Path(tmp) / 'build', Path(tmp) / 'out'
            # The fake app is 392 bytes; 75 % of a 0x100 slot is 192.
            fake_build(build, 'generic', table((0, 0x10, 0x20000, 0x100, 'ota_0')))
            code, err = self.run_main(['--build', str(build), '--out', str(out)])
            self.assertEqual(code, 1)
            self.assertIn("200 bytes over the size check's 75 %", err)
            self.assertFalse(out.exists())

    def test_the_default_build_is_the_image_s_directory(self):
        with mock.patch.dict(sys.modules, {'esptool': mock.Mock()}), \
                contextlib.redirect_stderr(io.StringIO()) as err:
            for image in s3_images.IMAGES:
                with mock.patch.object(package_fw, 'TARGET', Path('/nowhere/target')):
                    self.assertEqual(package_fw.main(['--image', image]), 2)
        missing = err.getvalue()
        self.assertIn(str(Path('/nowhere/target/build/flasher_args.json')), missing)
        self.assertIn(str(Path('/nowhere/target/build_r8-xip/flasher_args.json')), missing)
        self.assertIn(str(Path('/nowhere/target/build_r2-xip/flasher_args.json')), missing)


if __name__ == '__main__':
    unittest.main()
