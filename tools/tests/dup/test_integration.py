"""tools/dup.py with the real jscpd on a small tree (data/tree): one exact and one renamed copy.

The tree is copied to a temporary folder with the repo's jscpd.json. CI and
`validate.py --only dup` always run this test; elsewhere it is skipped, with
the install command, when the pinned jscpd is missing.
"""
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import dup
from validation import workspace

TREE = Path(__file__).resolve().parent / 'data' / 'tree'
CI = bool(os.environ.get('CI') or os.environ.get('GITHUB_ACTIONS'))


def find_jscpd():
    """The pinned jscpd, or the reason it can't be used here."""
    try:
        program = dup.jscpd_program()
    except dup.DupError as error:
        return None, str(error)
    version = workspace.jscpd_version(program)
    if version != workspace.JSCPD_VERSION:
        return None, (f'{program} reports {version or "no version"}, not jscpd {workspace.JSCPD_VERSION}; '
                      f'{workspace.ITEMS["dup.jscpd"].install}')
    return program, ''


class RealJscpdTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.program, problem = find_jscpd()
        if cls.program is None:
            if CI:
                raise AssertionError(f'jscpd is required in CI: {problem}')
            raise unittest.SkipTest(problem)

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        settings = self.root / dup.DUP_DIR
        settings.mkdir(parents=True)
        shutil.copy(dup.ROOT / dup.DUP_DIR / dup.CONFIG, settings / dup.CONFIG)
        shutil.copy(TREE / dup.COMPONENTS, settings / dup.COMPONENTS)
        self.add('src/alpha/filter.cpp', 'src/beta/filter_copy.cpp')
        self.git('init', '--quiet')
        self.base = ()   # no commit yet
        # CI names the base commit of the repo's own gate; these runs name theirs.
        environ = mock.patch.dict(os.environ)
        environ.start()
        self.addCleanup(environ.stop)
        os.environ.pop(dup.BASE_VARIABLE, None)

    def git(self, *argv):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.test', '-c', 'core.autocrlf=false',
                        *argv], cwd=self.root, check=True, capture_output=True)

    def commit(self):
        self.git('add', '--all')
        self.git('commit', '--quiet', '--message', 'x')
        self.base = ('--base', 'HEAD')

    def add(self, *files):
        for name in files:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(TREE / name, self.root / name)

    def run_dup(self, *argv):
        out = io.StringIO()
        with mock.patch('sys.stderr', new_callable=io.StringIO) as err:
            code = dup.main([*argv, '--root', str(self.root), '--jscpd', str(self.program),
                             *self.base], out=out)
        return code, out.getvalue() + err.getvalue()

    def report(self):
        return json.loads((self.root / dup.OUT_DIR / 'gate' / dup.JSON_OUT).read_text(encoding='utf-8'))

    def test_exact_and_renamed_copies_against_one_baseline_entry(self):
        code, text = self.run_dup('accept', 'src/alpha/filter.cpp:3', '--category', 'coincidental',
                                  '--reason', 'two filters')
        self.assertEqual(code, 0, text)
        entries = dup.load_baseline(dup.Paths(root=self.root))
        self.assertEqual(len(entries), 1)
        self.assertEqual(entries[0].kind, 'exact')
        self.assertEqual(entries[0].files, ['src/alpha/filter.cpp', 'src/beta/filter_copy.cpp'])
        self.assertTrue(entries[0].keys[0], 'the exact copy has a SARIF key')

        self.add('src/alpha/scale.py', 'src/beta/gain.py')
        code, text = self.run_dup('gate')
        self.assertEqual(code, 1, text)
        self.assertIn('new: a new copy, renamed', text)
        self.assertIn('src/alpha/scale.py:1-10', text)
        self.assertIn('src/beta/gain.py:1-10', text)
        groups = {group['kind']: group for group in self.report()['groups']}
        self.assertEqual(groups['exact']['state'], 'known')
        self.assertEqual(groups['renamed']['state'], 'new')
        self.assertTrue(groups['renamed']['keys'][0]['key'], 'the renamed copy has a SARIF key')
        self.assertTrue(groups['renamed']['cross_component'])
        for name in (dup.SARIF_REPORT, dup.TEXT_REPORT, dup.SUMMARY):
            self.assertTrue((self.root / dup.OUT_DIR / 'gate' / name).is_file(), name)

        code, text = self.run_dup('accept', 'src/beta/gain.py:3', '--category', 'coincidental',
                                  '--reason', 'two unrelated scalers')
        self.assertEqual(code, 0, text)
        code, text = self.run_dup('gate')
        self.assertEqual(code, 0, text)
        self.assertIn('0 new, 0 grown, 0 changed, 0 stale, 0 out of date, 2 known', text)

        # Lines added above a copy change nothing in the baseline.
        self.commit()
        copy = self.root / 'src/beta/filter_copy.cpp'
        copy.write_text('// one\n// two\n' + copy.read_text(encoding='utf-8'), encoding='utf-8', newline='\n')
        before = (self.root / dup.DUP_DIR / dup.BASELINE).read_text(encoding='utf-8')
        self.assertEqual(self.run_dup('gate')[0], 0)
        self.assertEqual(self.run_dup('update')[0], 0)
        self.assertEqual((self.root / dup.DUP_DIR / dup.BASELINE).read_text(encoding='utf-8'), before)

        # An edit inside the copy, with its lines moved: the base commit's scan still finds its entry.
        gain = self.root / 'src/beta/gain.py'
        gain.write_text('# moved\n' + gain.read_text(encoding='utf-8').replace('    ', '     ', 1), encoding='utf-8',
                        newline='\n')
        code, text = self.run_dup('gate')
        self.assertEqual(code, 1, text)
        self.assertIn('0 new, 0 grown, 1 changed, 0 stale', text)
        self.assertEqual(self.run_dup('update')[0], 0)
        code, text = self.run_dup('gate')
        self.assertEqual(code, 0, text)
        self.assertEqual({entry.reason for entry in dup.load_baseline(dup.Paths(root=self.root))},
                         {'two filters', 'two unrelated scalers'})
        self.commit()

        # The base scan is kept, and made again for another commit (DRIVELINK_DUP_BASE names it as CI does).
        kept = self.root / dup.OUT_DIR / 'base/base.txt'
        self.base = ()
        self.git('update-ref', 'refs/remotes/origin/main', 'HEAD')   # the default: where the branch left origin/main
        first = kept.read_text(encoding='utf-8')
        with mock.patch.object(dup, 'write_tree', side_effect=dup.write_tree) as written:
            with mock.patch.dict(os.environ, {dup.BASE_VARIABLE: 'HEAD^1'}):   # the runs above scanned it
                self.assertEqual(self.run_dup('gate')[0], 0)
            self.assertEqual((written.call_count, kept.read_text(encoding='utf-8')), (0, first))
            self.assertEqual(self.run_dup('gate')[0], 0)
            self.assertEqual(self.run_dup('gate')[0], 0)
            self.assertEqual(written.call_count, 1)
        self.assertNotEqual(kept.read_text(encoding='utf-8'), first)
        code, text = self.run_dup('gate', '--base', 'nowhere')
        self.assertEqual(code, 2)
        self.assertIn('no base commit nowhere', text)
        self.base = ('--base', 'HEAD')

        # So does a renamed file.
        (self.root / 'src/beta/filter_copy.cpp').rename(self.root / 'src/beta/filter_moved.cpp')
        code, text = self.run_dup('gate')
        self.assertEqual(code, 1, text)
        self.assertIn('1 changed', text)
        code, text = self.run_dup('update')
        self.assertEqual(code, 0, text)
        code, text = self.run_dup('gate')
        self.assertIn('2 known', text)
        self.commit()

        # One more identical copy is new, though it shares the entry's key.
        shutil.copy(self.root / 'src/alpha/filter.cpp', self.root / 'src/beta/third.cpp')
        code, text = self.run_dup('gate')
        self.assertEqual(code, 1, text)
        self.assertIn('new: a new place of a known copy', text)
        (self.root / 'src/beta/third.cpp').unlink()

        # Deleting one side leaves the entry stale until update.
        (self.root / 'src/beta/filter_moved.cpp').unlink()
        code, text = self.run_dup('gate')
        self.assertEqual(code, 1, text)
        self.assertIn('1 stale', text)
        self.assertEqual(self.run_dup('update')[0], 0)
        code, text = self.run_dup('gate')
        self.assertEqual(code, 0, text)
        self.assertIn('1 known', text)


if __name__ == '__main__':
    unittest.main()
