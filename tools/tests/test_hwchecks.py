"""tools/hwchecks.py: what a complete check file is, and which checks a filter lists."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hwchecks

GOOD = """---
title: Motor smoke
boards: esp32s3
needs: motor, scope
phase: demo:X1
---

## Run

`motor_smoke.py`

## Pass

Zero overruns.
"""
STATUS = """| Phase | State | PR |
|---|---|---|
| X0 | merged | |
| X1 | planned | |
"""


class HwChecksTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.folder = self.root / hwchecks.FOLDER
        self.folder.mkdir(parents=True)
        (self.root / 'plans/demo').mkdir()
        (self.root / 'plans/demo/status.md').write_text(STATUS, encoding='utf-8')
        (self.folder / 'README.md').write_text('# not a check\n', encoding='utf-8')

    def write(self, name, text):
        (self.folder / name).write_text(text, encoding='utf-8')

    def problems(self, text, name='motor-smoke.md'):
        self.write(name, text)
        return [message for _, message in hwchecks.problems(self.root)]

    def run_main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = hwchecks.main(list(argv), root=self.root)
        return code, out.getvalue()

    def test_complete_file_passes(self):
        self.assertEqual(self.problems(GOOD), [])
        self.assertEqual(self.run_main('check')[0], 0)

    def test_needs_and_phase_are_optional(self):
        self.assertEqual(self.problems(GOOD.replace('needs: motor, scope\nphase: demo:X1\n', '')), [])

    def test_incomplete_files_are_reported(self):
        cases = {
            'needs title': GOOD.replace('title: Motor smoke\n', ''),
            'needs boards': GOOD.replace('boards: esp32s3', 'boards:'),
            "unknown front matter key 'status'": GOOD.replace('phase:', 'status: open\nphase:'),
            "unknown board 's3'": GOOD.replace('esp32s3', 's3'),
            "unknown need 'laser'": GOOD.replace('scope', 'laser'),
            "phase 'demo:X9'": GOOD.replace('X1', 'X9'),
            "phase 'demo'": GOOD.replace('demo:X1', 'demo'),
            '"## Pass" section': GOOD.replace('Zero overruns.', ''),
            '"## Run" section': GOOD.replace('## Run', '## Steps'),
            'names a run': GOOD + 'Passed in 20261226-045428-efc048d.\n',
            'is over': GOOD + 'x\n' * hwchecks.MAX_LINES,
            'no closing ---': GOOD.replace('demo:X1\n---', 'demo:X1'),
            'needs a "## ': '# No front matter\n',
        }
        for expected, text in cases.items():
            with self.subTest(expected):
                found = self.problems(text)
                self.assertTrue(any(expected in message for message in found), found)
        self.assertEqual(self.run_main('check')[0], 1)

    def test_bad_file_name(self):
        self.assertIn('lowercase', self.problems(GOOD, 'Motor_Smoke.md')[0])

    def names(self, **filters):
        checks = [hwchecks.parse(path) for path in hwchecks.files(self.root)]
        return [check.name for check in hwchecks.select(checks, **filters)]

    def test_filters(self):
        self.write('motor-smoke.md', GOOD)
        self.write('bare-boot.md', GOOD.replace('needs: motor, scope\nphase: demo:X1\n', ''))
        self.write('pair.md', GOOD.replace('esp32s3', 'h723, s3-aux').replace('motor, scope', 'fixture'))
        self.assertEqual(self.names(needs=['motor']), ['motor-smoke'])
        self.assertEqual(self.names(board='h723'), ['pair'])
        self.assertEqual(self.names(phase='demo:x1'), ['motor-smoke', 'pair'])
        self.assertEqual(self.names(have=['esp32s3']), ['bare-boot'])
        self.assertEqual(self.names(have=['esp32s3', 'motor', 'scope']), ['bare-boot', 'motor-smoke'])
        self.assertEqual(self.names(have=['h723', 's3-aux']), [])  # no fixture
        self.assertEqual(self.names(board='h723', have=['fixture', 's3-aux']), ['pair'])

    def test_have_lists_a_check_that_misses_a_board_last_and_names_it(self):
        self.write('either.md', GOOD.replace('esp32s3', 'esp32s3, h723').replace('motor, scope', 'fixture'))
        self.write('whole.md', GOOD.replace('motor, scope', 'fixture'))
        self.assertEqual(self.names(have=['esp32s3', 'fixture']), ['whole', 'either'])
        _, out = self.run_main('list', '--board', 'esp32s3', '--have', 'fixture')
        self.assertRegex(out, r'either +h723 +esp32s3, h723')
        self.assertNotIn('missing', self.run_main('list')[1])

    def test_list_flags_a_merged_phase_and_skips_incomplete_files(self):
        self.write('motor-smoke.md', GOOD.replace('X1', 'X0'))
        self.write('broken.md', '# nothing\n')
        code, out = self.run_main('list')
        self.assertEqual(code, 0)
        self.assertIn('demo:X0 (merged: name another phase)', out)
        self.assertIn('some files are incomplete', out)

    def test_list_refuses_an_unknown_word(self):
        with self.assertRaises(SystemExit):
            self.run_main('list', '--needs', 'laser')


if __name__ == '__main__':
    unittest.main()
