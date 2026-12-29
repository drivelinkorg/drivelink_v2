"""Every file that a main's firmware is built from has an area in tools/hilrun/areas.toml (hw_tests/D-79).

Here and not in hil-unit, which a change of the firmware doesn't select. It needs no pytest and no pyserial.
"""
from pathlib import Path
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from hilrun import areas
from hilrun.uses import is_test_file
from validation import config


class HilAreasTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # CI's containers run as root over the runner user's checkout (test_code.py, GitAgreementTest).
        listed = subprocess.run(['git', '-c', f'safe.directory={config.ROOT.as_posix()}', 'ls-files', '-z'],
                                cwd=config.ROOT, capture_output=True, check=True)
        cls.files = [path for path in listed.stdout.decode('utf-8').split('\0') if path]
        cls.table = areas.load()

    def test_every_firmware_file_has_an_area(self):
        left = [path for path in self.files if areas.mains_that_build(path) and self.table.find(path) is None
                and not areas.matches(path, self.table.ignored) and not is_test_file(path)]
        self.assertEqual(left, [], 'give each an area in tools/hilrun/areas.toml, which picks the hardware tests of a '
                                   'change (tools/hilrun/README.md)')

    def test_every_pattern_holds_a_file(self):
        lists = {'ignored': self.table.ignored, 'generic': self.table.generic,
                 **{area.name: area.paths for area in self.table.areas}}
        for name, patterns in lists.items():
            with self.subTest(name):
                self.assertEqual([pattern for pattern in patterns
                                  if not any(areas.matches(path, [pattern]) for path in self.files)], [])

    def test_every_generic_path_is_built_or_builds_the_s3(self):
        for pattern in self.table.generic:
            with self.subTest(pattern):
                self.assertTrue('esp32s3' in areas.mains_that_build(pattern) or pattern.startswith('tools/'))


if __name__ == '__main__':
    unittest.main()
