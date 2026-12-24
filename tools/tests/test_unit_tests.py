"""tools/unit_tests.py on small test files in a temporary folder."""
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import unit_tests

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

    def test_a_filter_ignores_helpers_and_classes_without_tests(self):
        self.write('test_a.py', PASSES)
        self.write('test_b.py', 'def more(): pass\n' + PASSES.replace('test_more', 'test_other'))
        self.write('test_c.py', 'class more_setup: pass\n' + PASSES.replace('test_more', 'test_other'))
        code, out = self.run_all('more')
        self.assertEqual(code, 0, out)
        self.assertNotIn('test_b.py', out)
        self.assertIn('1 tests in 2 files', out)
        (self.root / 't/test_a.py').unlink()
        self.assertEqual(self.run_all('more')[0], 1)  # only the class matched, so nothing ran

    def test_a_file_that_does_not_import_fails_under_a_filter_too(self):
        self.write('test_a.py', PASSES)
        self.write('test_b.py', 'import no_such_module\n' + PASSES)
        self.assertEqual(self.run_all('test_more')[0], 1)

    def test_an_unknown_filter_is_an_error(self):
        self.assertEqual(unit_tests.main(['no-such-test-anywhere-' + 'x' * 3]), 1)


if __name__ == '__main__':
    unittest.main()
