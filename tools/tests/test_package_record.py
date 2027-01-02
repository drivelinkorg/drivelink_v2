"""The package record: the schema, the checks beyond it, and the numbers read from the code."""
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import json_schema
import package_record
from package_common import Failure

COMMIT = '1234567' + 33 * 'a'
MAIN = '0.3.3-main.2982+g1234567'


class RecordTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        patch = mock.patch.object(package_record.version, 'commit', return_value=COMMIT)
        patch.start()
        self.addCleanup(patch.stop)

    def files(self, *files):
        entries = []
        for name, role, address in files:
            (self.folder / name).write_bytes(name.encode() * 4)
            entries.append(package_record.file_entry(self.folder / name, role, address))
        return entries

    def main_record(self, **changes):
        return package_record.firmware(MAIN, **{**dict(
            image='stm32h723', role='main', mcu_name='stm32h723', boards=['weact_mini_stm32h723'],
            description='WeAct MiniSTM32H723', methods=['dfu', 'ota'], needs={'loader_boot_abi': 1},
            files=self.files(('loader.bin', 'loader', 0x08000000), ('app.bin', 'app', 0x08020000))), **changes})

    def aux_record(self, **changes):
        return package_record.firmware(MAIN, **{**dict(
            image='s3aux_i2c', role='aux', mcu_name='esp32s3', boards=['esp32s3_aux_devkit_i2c'],
            description='Aux on I2C', methods=['serial_rom'], bus={'type': 'i2c', 'clock_hz': 400000},
            files=self.files(('app.bin', 'app', 0x10000))), **changes})

    def app_record(self):
        return package_record.app(MAIN, system='ubuntu', release='24.04', arch='arm64',
                                  files=self.files(('drivelink-cli_0.3.3~main.2982+g1234567~ubuntu24.04_arm64.deb',
                                                    'deb', None)))

    def test_good_records(self):
        for record in (self.main_record(), self.aux_record(), self.app_record()):
            self.assertEqual(package_record.problems(record, self.folder), [], record['name'])
        main = self.main_record(not_public='Shared USB IDs')
        self.assertEqual(package_record.problems(main), [])
        self.assertEqual(main['public'], {'allowed': False, 'reason': 'Shared USB IDs'})
        self.assertEqual(main['target']['boards'],
                         [{'id': 4, 'name': 'weact_mini_stm32h723', 'title': 'WeAct MiniSTM32H723'}])
        self.assertEqual(main['target']['mcu'], {'id': 3, 'name': 'stm32h723'})
        self.assertEqual(self.app_record()['name'], 'ubuntu24.04-arm64')

    def test_a_role_speaks_what_it_has(self):
        self.assertEqual(set(self.main_record()['speaks']), {'core', 'aux_link', 'diag', 'app_descriptor'})
        self.assertEqual(set(self.aux_record()['speaks']), {'aux_link', 'app_descriptor'})
        self.assertIn('agent', self.app_record()['speaks'])
        self.assertIn('stores', self.main_record())
        self.assertNotIn('stores', self.aux_record())

    def test_wrong_records(self):
        good = self.main_record()

        def change(path, value):
            record = copy.deepcopy(good)
            *parents, last = path
            at = record
            for key in parents:
                at = at[key]
            if value is None:
                del at[last]
            else:
                at[last] = value
            return record
        cases = [
            (['schema'], '2.0', 'record.schema'),
            (['kind'], 'driver', 'record.kind'),
            (['version'], '0.3.3-main.29820000+g1234567890abcde', 'longer than 31'),
            (['channel'], 'release', 'is a main version'),
            (['commit'], 40 * 'b', 'is not the commit'),
            (['built'], '2027-01-02', 'record.built'),
            (['public'], {'allowed': False}, 'reason is missing'),
            (['methods'], None, 'methods is missing'),
            (['methods'], ['jtag'], 'record.methods[0]'),
            (['target', 'mcu'], None, 'mcu is missing'),
            (['target', 'os'], 'windows', 'os is unknown'),
            (['speaks', 'core'], True, 'must be of type integer'),
            (['speaks', 'core'], 0, 'out of range'),
            (['needs', 'loader'], 1, 'loader is unknown'),
            (['files'], [], 'at least 1'),
            (['files', 0, 'address'], None, 'address is missing'),
            (['files', 0, 'role'], 'installer', 'record.files[0].role'),
            (['files', 1, 'role'], 'bootloader', 'no app'),
            (['methods'], ['aux_update'], 'record.methods[0]'),
            (['speaks', 'core'], None, 'core is missing'),
            (['stores'], None, 'stores is missing'),
            (['target', 'image'], 'esp32s3', 'is not the image esp32s3'),
            (['files', 0, 'name'], '../app.bin', 'wrong form'),
            (['files', 0, 'name'], 'app.bin', 'listed twice'),
            (['files', 0, 'size'], 0x20001, 'app.bin overlaps loader.bin'),
        ]
        for path, value, expected in cases:
            with self.subTest(path=path, value=value):
                found = package_record.problems(change(path, value))
                self.assertTrue(any(expected in line for line in found), found)

    def test_an_aux_names_its_bus(self):
        record = self.aux_record(bus=None)
        self.assertEqual(package_record.problems(record), ['record.target: bus is missing'])

    def test_the_merged_image_may_cover_the_parts(self):
        files = self.files(('merged.bin', 'merged', 0), ('app.bin', 'app', 0))
        self.assertEqual(package_record.problems(self.main_record(files=files)), [])

    def test_an_app_is_named_after_its_system(self):
        record = self.app_record()
        record['name'] = 'windows-amd64'
        self.assertEqual(package_record.problems(record), ['record.name: windows-amd64 is not ubuntu24.04-arm64'])

    def test_the_files_are_checked(self):
        record = self.main_record()
        (self.folder / 'app.bin').write_bytes(b'other')
        (self.folder / 'loader.bin').unlink()
        self.assertEqual(package_record.problems(record, self.folder),
                         ['loader.bin: missing', 'app.bin: size or SHA-256 differs from the record'])
        with self.assertRaisesRegex(Failure, 'loader.bin: missing'):
            package_record.write(record, self.folder / 'package.json', self.folder)
        self.assertFalse((self.folder / 'package.json').exists())

    def test_a_constant_that_moved_is_an_error(self):
        root = self.folder / 'tree'
        for path, _ in package_record.CONSTANTS.values():
            (root / path).parent.mkdir(parents=True, exist_ok=True)
            (root / path).write_bytes((package_record.ROOT / path).read_bytes())
        self.assertEqual(package_record.versions(root), package_record.versions())
        path = root / package_record.CONSTANTS['core'][0]
        path.write_text('inline constexpr int kVersion = 15;\n', encoding='utf-8')
        with self.assertRaisesRegex(Failure, 'core_codec.hpp: expected one constant kVersion, found 0'):
            package_record.versions(root)

    def test_unknown_names_are_refused(self):
        for call in (lambda: package_record.mcu('esp32'), lambda: package_record.mcu('esp32s3_devkit')):
            with self.assertRaises(Failure):
                call()

    def test_command(self):
        package_record.write(self.main_record(), self.folder / 'package.json', self.folder)
        self.assertEqual(json.loads((self.folder / 'package.json').read_text(encoding='utf-8'))['version'], MAIN)
        with mock.patch('builtins.print'):
            self.assertEqual(package_record.main(['check', str(self.folder)]), 0)
            (self.folder / 'app.bin').write_bytes(b'other')
            self.assertEqual(package_record.main(['check', str(self.folder / 'package.json')]), 1)


class SchemaTest(unittest.TestCase):
    def test_an_unknown_keyword_is_an_error(self):
        # It would otherwise check nothing and nobody would notice.
        for schema in ({'minItem': 1}, {'type': 'number'}, {'$ref': '#/$defs/other'}):
            with self.assertRaises(json_schema.SchemaError):
                json_schema.problems('x', schema)

    def test_patterns_match_the_whole_text(self):
        self.assertEqual(json_schema.problems('ab', {'pattern': 'ab'}), [])
        self.assertEqual(len(json_schema.problems('abc', {'pattern': 'ab'})), 1)


if __name__ == '__main__':
    unittest.main()
