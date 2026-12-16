"""Tests for pathspecs.py, the git pathspec matching behind --affected."""
import subprocess
import unittest

from ._helpers import TOOLS_DIR  # noqa: F401
from validation import checks, ci_affected, config, pathspecs


class MatchTest(unittest.TestCase):
    def test_a_plain_path_is_itself_and_everything_under_it(self):
        self.assertTrue(pathspecs.matches('protocol', ['protocol']))
        self.assertTrue(pathspecs.matches('protocol/defs/core.yaml', ['protocol']))
        self.assertFalse(pathspecs.matches('protocols/x', ['protocol']))
        self.assertFalse(pathspecs.matches('host/protocol/x', ['protocol']))
        self.assertTrue(pathspecs.matches('VERSION', ['VERSION']))
        self.assertFalse(pathspecs.matches('VERSION.txt', ['VERSION']))

    def test_dot_is_everything(self):
        self.assertTrue(pathspecs.matches('a/b/c.cpp', ['.']))

    def test_excludes_win_and_only_excludes_mean_everything_else(self):
        specs = ['host', ':(exclude)host/ros']
        self.assertTrue(pathspecs.matches('host/gui/main.cpp', specs))
        self.assertFalse(pathspecs.matches('host/ros/node.cpp', specs))
        self.assertTrue(pathspecs.matches('firmware/x.cpp', [':(exclude)plans']))
        self.assertFalse(pathspecs.matches('plans/x.md', [':(exclude)plans']))

    def test_the_markdown_glob_matches_in_every_folder(self):
        specs = ['.', ':(exclude,glob)**/*.md']
        self.assertFalse(pathspecs.matches('README.md', specs))
        self.assertFalse(pathspecs.matches('host/gui/README.md', specs))
        self.assertTrue(pathspecs.matches('host/gui/README.md.in', specs))
        self.assertTrue(pathspecs.matches('host/gui/md', specs))

    def test_unsupported_forms_are_refused(self):
        for spec in ('src/*.cpp', ':!plans', ':(icase)docs', ':(glob)[ab].md', ':(top)x'):
            with self.subTest(spec=spec), self.assertRaises(ValueError):
                pathspecs.matches('x', [spec])


class GitAgreementTest(unittest.TestCase):
    """Every pathspec list the checks and CI jobs use selects what git selects
    from the repository's own files."""

    def ls_files(self, *specs):
        # CI's containers run as root over the runner user's checkout, which git
        # refuses as dubious ownership unless the command line trusts it.
        result = subprocess.run(['git', '-c', f'safe.directory={config.ROOT.as_posix()}',
                                 'ls-files', '-z', '--', *specs], cwd=config.ROOT, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        return sorted(path for path in result.stdout.decode('utf-8', 'surrogateescape').split('\0') if path)

    def test_python_matching_agrees_with_git_ls_files(self):
        everything = self.ls_files()
        lists = {f'check {check.name}': checks.check_pathspec(check) for check in checks.CHECKS}
        lists.update({f'job {job}': list(spec.inputs) for job, spec in ci_affected.CI_JOBS.items() if spec.inputs})
        lists['SELECTS_ALL'] = list(ci_affected.SELECTS_ALL)
        for name, specs in lists.items():
            with self.subTest(name):
                self.assertEqual(pathspecs.select(everything, specs), self.ls_files(*specs))


if __name__ == '__main__':
    unittest.main()
