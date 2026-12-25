"""What the code must keep true: the `gen` check runs these (tools/tests/repo/README.md)."""
from pathlib import Path
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
import agent_docs  # noqa: E402
import decisions  # noqa: E402
import guide_sync  # noqa: E402
import package_linux  # noqa: E402
import unit_tests  # noqa: E402
from validation import checks, ci_affected, config, pathspecs  # noqa: E402


class AgentDocsTest(unittest.TestCase):
    def test_the_repository_passes(self):
        """The real tree, as `docs` checks it: a code change can break a decision ID or the
        index, or add a component without a README, and doesn't select `docs`."""
        self.assertEqual([str(p) for p in agent_docs.check()], [])

    def test_every_file_scanned_for_citations_selects_a_check_of_the_index(self):
        # A new or removed citation makes docs/decisions/README.md stale. docs checks the index, and
        # so does gen, through the test above. SELECTS_ALL doesn't count: it widens only CI's
        # selection, and `quick` reuses a pass until an input changes (feedback 445).
        specs = [checks.check_pathspec(c) for c in checks.CHECKS if c.name in ('gen', 'docs')]
        repo, settings = agent_docs.Repo.load(config.ROOT), agent_docs.load_config(config.ROOT)
        scanned = [path for path, _ in decisions.scan_files(repo, settings)]
        self.assertTrue(scanned)
        self.assertEqual([path for path in scanned if not any(pathspecs.matches(path, spec) for spec in specs)], [])


class ToolTestsTest(unittest.TestCase):
    def test_every_test_file_is_run_by_one_check(self):
        # Here and not in `tools`, which a new file in another check's folder doesn't select.
        own = {file.path for file in unit_tests.test_files()}
        elsewhere = ('tools/tests/dup/', 'tools/tests/hil/', 'tools/tests/repo/code/', 'tools/tests/repo/records/')
        for path in (config.ROOT / 'tools').rglob('test_*.py'):
            name = path.relative_to(config.ROOT).as_posix()
            with self.subTest(name):
                self.assertEqual((name in own) + name.startswith(elsewhere), 1)
        self.assertLessEqual(set(unit_tests.SLOWEST), own)


class GuideMarkerTest(unittest.TestCase):
    def test_the_repository_marker(self):
        marker = guide_sync.read_marker(config.ROOT)
        self.assertRegex(marker['commit'], r'^[0-9a-f]{40}$')


class QmlPackagesTest(unittest.TestCase):
    def test_every_qml_import_has_a_package(self):
        # A module the GUI imports must be in Depends, or a clean install fails to load it.
        modules = {'QtQuick': 'qml6-module-qtquick', 'QtQuick.Controls': 'qml6-module-qtquick-controls',
                   'QtQuick.Templates': 'qml6-module-qtquick-templates',
                   'QtQuick.Layouts': 'qml6-module-qtquick-layouts', 'QtQuick.Window': 'qml6-module-qtquick-window',
                   'QtQuick.Dialogs': 'qml6-module-qtquick-dialogs', 'QtCore': 'qml6-module-qtcore',
                   'QtQml.Models': 'qml6-module-qtqml-models', 'QtQml': 'qml6-module-qtqml'}
        root = package_linux.ROOT / 'host/gui'
        imports = set()
        for qml in root.rglob('*.qml'):
            if 'tests' in qml.parts:
                continue
            for line in qml.read_text(encoding='utf-8').splitlines():
                if line.startswith('import Qt') and not line.startswith('import QtTest'):
                    name = line.split()[1]
                    imports.add('QtQuick.Controls' if name.startswith('QtQuick.Controls') else name)
        unknown = sorted(name for name in imports if name not in modules)
        self.assertEqual(unknown, [], 'add the package to QML_PACKAGES and this table')
        for name in imports:
            self.assertIn(modules[name], package_linux.QML_PACKAGES, name)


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
