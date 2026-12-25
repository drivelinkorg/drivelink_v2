"""tools/dup/components.yaml and the scanned files (tools/dup.py)."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import dup  # noqa: E402

PATHS = dup.Paths()


class RepositoryTest(unittest.TestCase):
    def test_every_scanned_file_is_in_exactly_one_component(self):
        components = dup.load_components(PATHS)
        files = dup.scanned_files(PATHS)
        self.assertGreater(len(files), 500)
        problems = []
        for path in files:
            found = components.matches(path)
            deepest = max(found, default=(0, ''))[0]
            names = {name for depth, name in found if depth == deepest}
            if len(names) != 1:
                problems.append(f'{path}: {sorted(names) or "no component"}')
        self.assertEqual(problems, [])

    def test_the_config_ignores_vendored_and_generated_code(self):
        files = set(dup.scanned_files(PATHS))
        self.assertFalse([path for path in files if path.startswith(('vendor/', 'guide/vendor/'))])
        self.assertFalse([path for path in files if '/gen/' in path and path.startswith(('protocol/', 'hwcaps/'))])
        self.assertNotIn('host/gui/theme/Theme.qml', files)

    def test_the_config_ignores_the_dup_test_data(self):
        # data/tree holds the integration test's deliberate copies
        self.assertFalse([path for path in dup.scanned_files(PATHS) if path.startswith('tools/tests/dup/data/')])

    def test_isolated_pairs_have_reasons(self):
        for a, b, reason in dup.load_components(PATHS).isolated:
            self.assertTrue(reason, (a, b))

    def test_every_critical_prefix_holds_scanned_files(self):
        critical = dup.load_components(PATHS).critical
        self.assertTrue(critical)
        files = dup.scanned_files(PATHS)
        self.assertEqual([prefix for prefix in critical if not any(path.startswith(prefix) for path in files)], [])


class ComponentsTest(unittest.TestCase):
    def components(self, text):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / dup.COMPONENTS).write_text(text, encoding='utf-8')
            return dup.load_components(dup.Paths(root=Path(folder), dup_dir=Path(folder)))

    def test_longest_prefix_and_star_folders(self):
        components = self.components(
            'components:\n  firmware/components/*/: "*"\n  firmware/: firmware\n  host/*/: host/*\n'
            'isolated:\n  - {folders: [host/gui, host/cli], reason: separate builds}\n')
        self.assertEqual(components.of('firmware/components/core/src/a.cpp'), 'core')
        self.assertEqual(components.of('firmware/main.cpp'), 'firmware')
        self.assertEqual(components.of('host/gui/qml/Main.qml'), 'host/gui')
        self.assertEqual(components.skip_isolated(), 'host/gui|host/cli')
        with self.assertRaisesRegex(dup.DupError, 'belongs to no component'):
            components.of('tools/dup.py')
        with self.assertRaisesRegex(dup.DupError, 'belongs to no component'):
            components.of('host/README')   # a file directly in host/ is in no host/* folder

    def test_bad_files_name_the_problem(self):
        for text, message in (('components: {}\n', 'map path prefixes'),
                              ('components:\n  tools: tools\n', 'ends in /'),
                              ('components:\n  tools/: "*"\n', 'needs a \\* folder'),
                              ('components:\n  tools/: tools\nisolated:\n  - {folders: [a, b]}\n', 'reason'),
                              ('components:\n  tools/: tools\ncritical: tools/\n', 'critical must list'),
                              ('other: 1\n', 'expected the keys')):
            with self.subTest(text=text), self.assertRaisesRegex(dup.DupError, message):
                self.components(text)


class ScannedFilesTest(unittest.TestCase):
    def test_ignore_globs(self):
        config = {'ignore': ['vendor/**', '**/node_modules/**', 'hwcaps/boards/*.cpp']}
        files = ['vendor/a.c', 'guide/node_modules/x/y.js', 'node_modules/z.js', 'hwcaps/boards/b.cpp',
                 'hwcaps/boards/sub/c.cpp', 'tools/x.py', 'docs/a.md']
        self.assertEqual(dup.scanned_files(PATHS, config, files), ['hwcaps/boards/sub/c.cpp', 'tools/x.py'])

    def test_a_file_that_is_not_in_git_yet_is_scanned_unless_ignored(self):
        # validate.py reuses the pass after the commit, so the file must count before it.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            subprocess.run(['git', 'init', '-q', folder], check=True, capture_output=True)
            (root / '.gitignore').write_text('out/\n')
            for name in ('tracked.py', 'new.py', 'out/ignored.py'):
                (root / name).parent.mkdir(exist_ok=True)
                (root / name).write_text('')
            subprocess.run(['git', 'add', 'tracked.py'], cwd=root, check=True, capture_output=True)
            self.assertEqual(dup.scanned_files(dup.Paths(root=root, dup_dir=root), {}), ['new.py', 'tracked.py'])


if __name__ == '__main__':
    unittest.main()
