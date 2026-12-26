"""The lint check: its plan, its inputs and its CI job. tools/tests/test_lint.py tests tools/lint.py."""
from pathlib import Path
import re
import unittest
from unittest import mock

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import lint
from validation import checks, ci_affected, config, pathspecs, plans, workspace


def check():
    return {c.name: c for c in checks.CHECKS}['lint']


class LintPlanTest(unittest.TestCase):
    def test_a_missing_tool_makes_the_check_unavailable_with_the_install_command(self):
        with mock.patch.object(workspace, 'resolve', side_effect=lambda key, *_args: workspace.Found(workspace.ITEMS[key])):
            with self.assertRaisesRegex(config.Unavailable, 'not found; .*pip install -r tools/requirements-lint.txt'):
                plans.plan_lint(1)

    def test_a_wrong_version_is_unavailable_too(self):
        def found(key, *_args):
            return workspace.Found(workspace.ITEMS[key], Path('/opt') / key, 'detected')
        with mock.patch.object(workspace, 'resolve', side_effect=found), \
                mock.patch.object(workspace, 'program_version', return_value='0.0.1'):
            with self.assertRaisesRegex(config.Unavailable, 'reports 0.0.1, not ruff'):
                plans.plan_lint(1)

    def test_it_runs_lint_with_the_found_programs(self):
        with mock.patch.object(workspace, 'lint_program', side_effect=lambda key: Path('/opt') / key):
            step, = plans.plan_lint(1)
        self.assertEqual(step.argv[1:], ['tools/lint.py'])
        for name in ('ruff', 'shellcheck', 'actionlint', 'zizmor'):
            self.assertEqual(step.env[f'DRIVELINK_{name.upper()}'], str(Path(f'/opt/lint.{name}')))


class LintCheckTest(unittest.TestCase):
    def test_every_file_it_reads_is_an_input(self):
        files = lint.select(config.ROOT, lint.listed_files(config.ROOT))
        read = {*files.python, *files.shell, *files.ci, *files.scanned, lint.RUFF_CONFIG, lint.ZIZMOR_CONFIG,
                workspace.LINT_REQUIREMENTS, 'tools/lint.py', 'tools/validation/workspace.py'}
        self.assertIn('host/agent/deploy/postinst', read)
        spec = checks.check_pathspec(check())
        self.assertEqual(sorted(read - set(pathspecs.select(sorted(read), spec))), [])

    def test_new_files_of_each_kind_select_it(self):
        spec = checks.check_pathspec(check())
        for folder in (*config.NOT_CODE, 'docs', 'tools', 'new'):
            for name in ('x.py', 'x.sh', 'script_without_a_suffix', 'x.cpp', 'x.hpp.in', 'x.qml', 'x.yml'):
                self.assertTrue(pathspecs.matches(f'{folder}/new/{name}', spec), f'{folder}/new/{name}')
        for path in ('docs/development.md', 'plans/new/status.md', '.claude/skills/new/SKILL.md', 'vendor/new/x.c',
                     'guide/src/content/docs/x.mdx', 'firmware/test/native/third_party/x/x.h'):
            self.assertFalse(pathspecs.matches(path, spec), path)

    def test_it_is_part_of_quick_and_has_its_own_ci_job(self):
        self.assertIn('lint', checks.QUICK)
        self.assertEqual(check().toolchain, tuple(workspace.LINT_PACKAGES))
        self.assertEqual(ci_affected.CI_JOBS['lint'], config.CiJob(('lint',)))   # `draft` is on by default

    def test_the_ci_job_runs_the_check_on_a_plain_runner(self):
        text = (config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        job = re.search(r'\n  lint:\n(.*?)(?=\n  [a-z][\w-]*:\n|\Z)', text, re.S).group(1)
        self.assertIn("jobs['lint']", job)
        self.assertIn('python -m pip install -r tools/requirements-lint.txt', job)
        self.assertIn('python tools/validate.py --only lint', job)
        self.assertNotIn('container:', job)
        needs = re.search(r'\n  ci-passed:\n.*?needs: \[(.*?)\]', text, re.S).group(1)
        self.assertIn('lint', re.split(r'[,\s]+', needs))

    def test_only_the_lint_job_installs_the_tools(self):
        # requirements-dev.txt brings them to a PC. actionlint-py has no wheel, so a job would build it.
        installs = {(path.name, name) for path in (config.ROOT / '.github/workflows').glob('*.yml')
                    for name in re.findall(r'pip install .*-r tools/requirements-(\w+)\.txt',
                                           path.read_text(encoding='utf-8'))}
        self.assertEqual(installs, {('ci.yml', 'lint')})


if __name__ == '__main__':
    unittest.main()
