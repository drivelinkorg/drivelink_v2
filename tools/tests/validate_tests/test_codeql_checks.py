"""The checks codeql and codeql-cpp: plans, inputs, the CI job and .github/workflows/codeql.yml.
tools/tests/test_codeql.py tests tools/codeql.py."""
import re
from types import SimpleNamespace
import unittest
from unittest import mock

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import codeql
import lint
from validation import checks, ci_affected, config, pathspecs, plans, toolchains

CHECKS = {check.name: check for check in checks.CHECKS}


class PlanTest(unittest.TestCase):
    def steps(self, plan, windows=False, ci=False, missing=''):
        done = SimpleNamespace(returncode=2 if missing else 0, stdout='', stderr=missing)
        with mock.patch.object(config, 'WINDOWS', windows), mock.patch.object(config, 'CI', ci), \
                mock.patch.object(toolchains, 'wsl_command', return_value=(['wsl.exe'], {})), \
                mock.patch.object(plans.subprocess, 'run', return_value=done) as run:
            return plan('4'), run.call_args.args[0]

    def test_it_runs_the_languages_of_a_pull_request(self):
        (step,), check = self.steps(plans.plan_codeql)
        self.assertEqual(step.argv[1:], ['tools/codeql.py', 'run', *codeql.PULL_REQUEST])
        self.assertEqual(check[1:], ['tools/codeql.py', 'check', *codeql.PULL_REQUEST])

    def test_only_a_pc_prints_the_findings_of_the_cpp(self):
        for ci in (True, False):
            (step,), check = self.steps(plans.plan_codeql_cpp, ci=ci)
            self.assertEqual(step.argv[2:5], ['run', 'cpp', '--sarif=build/codeql/sarif'])
            self.assertEqual('--count-only' in step.argv, ci)
            self.assertEqual(check[2:], ['check', 'cpp'])

    def test_on_windows_it_runs_in_wsl_with_the_files_that_windows_lists(self):
        (listing, step), check = self.steps(plans.plan_codeql, windows=True)
        self.assertEqual(listing.argv[1:], ['tools/codeql.py', 'list', 'build/codeql/files.txt'])
        for argv in (step.argv, check):
            self.assertEqual(argv[:6], ['wsl.exe', '--cd', str(config.ROOT), '--exec', 'python3', 'tools/codeql.py'])
        self.assertIn('--files=build/codeql/files.txt', step.argv)

    def test_without_codeql_it_is_unavailable_with_the_fix(self):
        for windows in (True, False):
            with self.assertRaisesRegex(config.Unavailable, 'codeql.py install'):
                self.steps(plans.plan_codeql, windows=windows, missing='not installed: tools/codeql.py install')


class SelectionTest(unittest.TestCase):
    def test_every_file_it_reads_is_an_input(self):
        files = lint.listed_files(config.ROOT)
        for name, languages in (('codeql', codeql.PULL_REQUEST), ('codeql-cpp', ('cpp',))):
            read = {file for file in files for key in languages if codeql.wanted(codeql.LANGUAGES[key], file)}
            read |= {'tools/codeql.py', 'tools/codeql.json', 'tools/lint.py', 'tools/pinned_download.py'}
            self.assertGreater(len(read), 100)
            spec = checks.check_pathspec(CHECKS[name])
            # Documentation and plans don't select the C++; a source file there would.
            missing = read - set(pathspecs.select(sorted(read), spec))
            self.assertEqual(sorted(missing), [], name)

    def test_what_selects_it(self):
        spec = checks.check_pathspec(CHECKS['codeql'])
        for path in ('tools/new.py', '.claude/skills/new/x.py', 'docs/new/x.py', 'guide/src/x.ts', '.github/workflows/x.yml'):
            self.assertTrue(pathspecs.matches(path, spec), path)
        for path in ('firmware/x.cpp', 'docs/x.md', 'vendor/x/x.py', 'guide/vendor/x/x.js', 'host/gui/app/X.qml'):
            self.assertFalse(pathspecs.matches(path, spec), path)

    def test_the_pull_request_check_has_its_own_job_and_the_cpp_none(self):
        self.assertEqual(ci_affected.CI_JOBS['codeql'], config.CiJob(('codeql',)))   # `draft` is on by default
        self.assertNotIn('codeql', checks.QUICK)
        self.assertTrue(CHECKS['codeql-cpp'].nightly)
        self.assertNotIn('codeql-cpp', [name for job in ci_affected.CI_JOBS.values() for name in job.checks])


class SuppressionTest(unittest.TestCase):
    def test_lint_reads_the_markers_wherever_codeql_obeys_them(self):
        for name, language in codeql.LANGUAGES.items():
            for suffix in language.suffixes:
                with self.subTest(suffix):
                    self.assertIsNotNone(lint.language(config.ROOT, f'.github/workflows/a{suffix}'), name)


class WorkflowTest(unittest.TestCase):
    @staticmethod
    def load(name):
        return yaml.safe_load((config.ROOT / '.github/workflows' / name).read_text(encoding='utf-8'))

    def test_the_ci_job_installs_the_pin_and_can_only_read(self):
        workflow = self.load('ci.yml')
        job = workflow['jobs']['codeql']
        self.assertEqual([step['run'] for step in job['steps'] if 'run' in step],
                         ['python tools/codeql.py install', 'python tools/validate.py --only codeql'])
        self.assertEqual(workflow['permissions'], {'contents': 'read'})
        self.assertNotIn('permissions', job)
        self.assertIn('codeql', workflow['jobs']['ci-passed']['needs'])

    def test_the_weekly_run_uploads_and_posts_on_main_only(self):
        workflow = self.load('codeql.yml')
        jobs = workflow['jobs']
        self.assertEqual(sorted(workflow[True]['pull_request']['paths']),   # YAML 1.1 reads the key `on` as true
                         ['.github/workflows/codeql.yml', 'tools/codeql.json', 'tools/codeql.py', 'tools/lint.py',
                          'tools/pinned_download.py', 'tools/validation/**'])
        self.assertEqual(workflow['permissions'], {'contents': 'read'})
        writes = {name: [scope for scope, access in job['permissions'].items() if access == 'write']
                  for name, job in jobs.items()}
        self.assertEqual(writes, {'cpp': ['security-events'], 'issue': ['issues']})
        upload = jobs['cpp']['steps'][-1]
        self.assertRegex(upload['uses'], r'\Agithub/codeql-action/upload-sarif@[0-9a-f]{40}\Z')
        for condition in (upload['if'], jobs['issue']['if']):
            self.assertIn("github.event_name != 'pull_request' && github.ref == 'refs/heads/main'", condition)

    def test_no_step_of_the_weekly_run_publishes_the_findings(self):
        text = (config.ROOT / '.github/workflows/codeql.yml').read_text(encoding='utf-8')
        for word in ('upload-artifact', 'GITHUB_STEP_SUMMARY'):
            self.assertNotIn(word, text)
        self.assertEqual(re.findall(r'validate\.py (.*)', text), ['--only codeql-cpp'])


if __name__ == '__main__':
    unittest.main()
