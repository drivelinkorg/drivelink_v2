import contextlib
import io
import unittest

from bench.cases import run_cases


def good(args, folder):
    (folder / 'file').write_text('x', encoding='utf-8')
    return f'good {args}'


def bad(_, folder):
    assert not list(folder.iterdir())
    raise AssertionError('broken')


class CasesTest(unittest.TestCase):
    def run_all(self, *cases):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            return run_cases(cases, 7, 'cases-'), out.getvalue()

    def test_all_pass(self):
        self.assertEqual(self.run_all(good), (0, 'PASS good 7\n'))

    def test_a_failure_hides_no_other_verdict(self):
        code, out = self.run_all(bad, good)
        self.assertEqual(code, 1)
        self.assertIn('FAIL bad', out)
        self.assertIn('broken', out)
        self.assertIn('PASS good 7', out)


if __name__ == '__main__':
    unittest.main()
