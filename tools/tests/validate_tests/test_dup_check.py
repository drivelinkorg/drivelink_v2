"""The dup check: its plan, its inputs and its CI job."""
import os
from pathlib import Path
import re
import unittest
from unittest import mock

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import dup
from validation import checks, ci_affected, config, pathspecs, plans, workspace


class DupPlanTest(unittest.TestCase):
    def test_missing_jscpd_makes_the_check_unavailable_with_the_install_command(self):
        with mock.patch.object(workspace, 'require', side_effect=workspace.WorkspaceError('jscpd not found; fix')):
            with self.assertRaisesRegex(config.Unavailable, 'jscpd not found; fix'):
                plans.plan_dup(1)

    def test_a_wrong_version_is_unavailable_too(self):
        with mock.patch.object(workspace, 'require', return_value=Path('/opt/jscpd')), \
                mock.patch.object(workspace, 'jscpd_version', return_value='5.0.0'):
            with self.assertRaises(config.Unavailable) as caught:
                plans.plan_dup(1)
        self.assertIn('reports 5.0.0, not jscpd 5.4.4', str(caught.exception))
        self.assertIn('pip install jscpd==5.4.4', str(caught.exception))

    def test_the_tests_run_before_the_gate_with_the_found_program(self):
        with mock.patch.object(workspace, 'require', return_value=Path('/opt/jscpd')), \
                mock.patch.object(workspace, 'jscpd_version', return_value=workspace.JSCPD_VERSION):
            tests, gate = plans.plan_dup(1)
        self.assertEqual(tests.argv[1:], ['-m', 'unittest', 'discover', '-s', 'tools/tests/dup'])
        self.assertEqual(tests.env['DRIVELINK_JSCPD'], str(Path('/opt/jscpd')))
        self.assertEqual(gate.argv[1:], ['tools/dup.py', 'gate', '--jscpd', str(Path('/opt/jscpd'))])

    def test_the_tests_do_not_inherit_indexed_git_options(self):
        # Feedback 519: Windows drops an empty value when a test restores os.environ, and then `git init` fails.
        launcher = {'GIT_CONFIG_COUNT': '1', 'GIT_CONFIG_KEY_0': 'safe.directory', 'GIT_CONFIG_VALUE_0': ''}
        with mock.patch.object(workspace, 'require', return_value=Path('/opt/jscpd')), \
                mock.patch.object(workspace, 'jscpd_version', return_value=workspace.JSCPD_VERSION), \
                mock.patch.dict(os.environ, launcher):
            tests, _ = plans.plan_dup(1)
        self.assertFalse(launcher.keys() & tests.env.keys())


class DupCheckTest(unittest.TestCase):
    def test_the_check_reads_scanned_code_and_its_own_files(self):
        check = {c.name: c for c in checks.CHECKS}['dup']
        self.assertEqual(check.toolchain, ('dup.jscpd',))
        for spec in ('tools/dup.py', 'tools/dup', 'tools/tests/dup', 'tools/requirements-dev.txt',
                     ':(glob)**/*.cpp', ':(glob)**/*.qml', ':(exclude)vendor'):
            self.assertIn(spec, check.inputs)
        self.assertNotIn(':(exclude)tools/tests/dup/data', check.inputs)
        self.assertEqual(ci_affected.CI_JOBS['dup'], config.CiJob(('dup',)))

    def test_every_file_its_tests_scan_is_an_input(self):
        # Feedback 447: a new script under .github had no component, and quick reused an old pass.
        check = {c.name: c for c in checks.CHECKS}['dup']
        files = [f'{folder}/new/x{suffix}' for folder in (*config.NOT_CODE, 'docs', 'tools', 'new')
                 for suffix in dup.SCANNED_SUFFIXES]
        scanned = dup.scanned_files(dup.Paths(), files=files)
        self.assertIn('.github/new/x.py', scanned)
        self.assertEqual(pathspecs.select(scanned, checks.check_pathspec(check)), scanned)
        for path in ('.github/workflows/ci.yml', 'plans/new/status.md', '.claude/skills/new/SKILL.md'):
            self.assertFalse(pathspecs.matches(path, checks.check_pathspec(check)), path)

    def test_the_ci_job_runs_the_check_and_publishes_its_reports(self):
        text = (config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        job = re.search(r'\n  dup:\n(.*?)(?=\n  [a-z][\w-]*:\n|\Z)', text, re.S).group(1)
        self.assertIn("jobs['dup']", job)
        self.assertIn('pip install PyYAML==6.0.3 "$(grep \'^jscpd==\' tools/requirements-dev.txt)"', job)
        self.assertIn('python tools/validate.py --only dup', job)
        self.assertIn('build/dup/gate/summary.md >> "$GITHUB_STEP_SUMMARY"', job)
        self.assertIn('actions/upload-artifact', job)

    def test_no_job_writes_code_scanning_results(self):
        for path in (config.ROOT / '.github/workflows').glob('*.yml'):   # static_analysis/D-17
            if path.name == 'codeql.yml':   # its one job that may is in test_codeql_checks.py
                continue
            text = path.read_text(encoding='utf-8')
            self.assertNotIn('security-events: write', text, path.name)
            self.assertNotIn('upload-sarif', text, path.name)


if __name__ == '__main__':
    unittest.main()
