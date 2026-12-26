"""Tests for pathspecs.py, the git pathspec matching behind --affected."""
import unittest

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
from validation import pathspecs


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


if __name__ == '__main__':
    unittest.main()
