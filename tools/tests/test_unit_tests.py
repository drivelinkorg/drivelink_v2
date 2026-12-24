"""tools/unit_tests.py on small test files in a temporary folder."""
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import unit_tests
from validation import config

PASSES = 'import unittest\nclass Good(unittest.TestCase):\n    def test_adds(self): pass\n    def test_more(self): pass\n'
FAILS = 'import unittest\nclass Bad(unittest.TestCase):\n    def test_breaks(self): self.fail("told you")\n'


class RunnerTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / 't').mkdir()

    def write(self, name, text):
        (self.root / 't' / name).write_text(text, encoding='utf-8')

    def files(self, text=''):
        return unit_tests.select(unit_tests.test_files(self.root, (('t', 't'),)), text, self.root)

    def run_all(self, text=''):
        out = io.StringIO()
        files, pattern = self.files(text)
        return unit_tests.run(files, pattern, 2, self.root, out), out.getvalue()

    def test_passing_files_are_counted(self):
        self.write('test_a.py', PASSES)
        self.write('test_b.py', PASSES)
        code, out = self.run_all()
        self.assertEqual(code, 0)
        self.assertIn('4 tests in 2 files', out)

    def test_a_failure_prints_its_output_and_fails(self):
        self.write('test_a.py', PASSES)
        self.write('test_b.py', FAILS)
        code, out = self.run_all()
        self.assertEqual(code, 1)
        self.assertIn('told you', out)
        self.assertIn('FAILED: t/test_b.py', out)

    def test_a_file_without_a_test_fails(self):
        self.write('test_a.py', PASSES)
        self.write('test_empty.py', 'import unittest\n')
        code, out = self.run_all()
        self.assertEqual(code, 1)
        self.assertIn('FAILED: t/test_empty.py', out)

    def test_the_filter_takes_a_file_or_a_test(self):
        self.write('test_a.py', PASSES)
        self.write('test_b.py', FAILS)
        self.assertEqual([file.path for file in self.files('test_a')[0]], ['t/test_a.py'])
        code, out = self.run_all('test_more')
        self.assertEqual(code, 0)
        self.assertIn('1 tests in 1 files', out)
        self.assertEqual(self.files('nothing')[0], [])


class RepositoryTest(unittest.TestCase):
    def test_every_test_file_is_run_by_one_check(self):
        own = {file.path for file in unit_tests.test_files()}
        elsewhere = ('tools/tests/dup/', 'tools/tests/hil/', 'tools/tests/repo/code/', 'tools/tests/repo/records/')
        for path in (config.ROOT / 'tools').rglob('test_*.py'):
            name = path.relative_to(config.ROOT).as_posix()
            with self.subTest(name):
                self.assertEqual((name in own) + name.startswith(elsewhere), 1)
        self.assertLessEqual(set(unit_tests.SLOWEST), own)

    def test_an_unknown_filter_is_an_error(self):
        self.assertEqual(unit_tests.main(['no-such-test-anywhere-' + 'x' * 3]), 1)


if __name__ == '__main__':
    unittest.main()
