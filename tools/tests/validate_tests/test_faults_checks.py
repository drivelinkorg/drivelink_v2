"""The checks faults and faults-all: what selects them, their plans, their CI job and .github/workflows/faults.yml.
tools/tests/test_faults.py tests tools/faults.py."""
import re
import unittest
from unittest import mock

import yaml

from ._nightly import NightlyWorkflowTests
import faults
from validation import checks, ci_affected, ci_images, config, containers, pathspecs, plans, state

FILES = ['.github/workflows/faults.yml', 'tools/faults.py', 'tools/tests/test_faults.py']
CHECK, ALL = (next(check for check in checks.CHECKS if check.name == name) for name in ('faults', 'faults-all'))


def selected(*names):
    """(checks, jobs) that a pull request with these changed files gets."""
    with mock.patch.object(state, 'git', return_value='\0'.join(names).encode()):
        chosen, own, _ = ci_affected.affected('base')
    return chosen, {job for job, on in ci_affected.ci_jobs(chosen, own, pr=True, draft=True).items() if on}


class SelectionTest(unittest.TestCase):
    def test_every_file_that_an_entry_names_starts_the_job_on_a_draft_too(self):
        catalog = faults.read_catalog()
        self.assertEqual(catalog.problems, [])
        named = {entry.file for entry in catalog.entries}
        named |= {file for entry in catalog.entries for test in entry.tests for file in (test.file, *test.body)}
        self.assertTrue(named)
        for name in (*sorted(named), 'tools/faults.py', 'tools/faults/cases.yaml', 'tools/faults/catalog/new.yaml'):
            with self.subTest(name):
                chosen, jobs = selected(name)
                self.assertIn('faults', chosen)
                self.assertIn('faults', jobs)

    def test_no_other_file_starts_it(self):
        for name in ('firmware/components/core/README.md', 'firmware/components/pid/src/pid.cpp', 'tools/faults/README.md',
                     'tools/tests/test_faults.py', 'tools/cmake_tests.py', 'host/test/hil/conftest.py', 'docs/development.md'):
            with self.subTest(name):
                chosen, jobs = selected(name)
                self.assertNotIn('faults', chosen)
                self.assertNotIn('faults', jobs)

    def test_a_catalog_whose_names_cannot_be_read_selects_it_for_every_change(self):
        everything = config.Check('faults', '', None, inputs=None)   # what checks.py makes of named_files() == None
        self.assertTrue(pathspecs.matches('host/cli/src/main.cpp', checks.check_pathspec(everything)))
        self.assertIsNotNone(checks.FAULTS_NAMED)
        self.assertEqual(set(checks.FAULTS_NAMED) - set(CHECK.inputs), set())

    def test_only_its_workflow_runs_the_whole_catalog(self):
        self.assertTrue(ALL.nightly)
        self.assertNotIn('faults-all', {name for job in ci_affected.CI_JOBS.values() for name in job.checks})
        for name in checks.FAULTS_NAMED:
            self.assertTrue(pathspecs.matches(name, checks.check_pathspec(ALL)), name)


class PlanTest(unittest.TestCase):
    def test_no_pass_of_the_touched_entries_is_reused(self):
        # The base commit and the files of the builds that no entry names count too.
        with mock.patch.object(config, 'CI', False), mock.patch.object(state, 'git', return_value=b'VERSION\0'):
            self.assertIsNone(state.fingerprint(CHECK))
            self.assertIsNotNone(state.fingerprint(ALL))

    def test_each_check_runs_its_choice_of_the_catalog(self):
        with mock.patch.object(faults, 'need_toolchains') as need:
            for check, choice in ((CHECK, '--changed'), (ALL, '--all')):
                [step] = check.plan('3')
                self.assertEqual(step.argv[1:], ['tools/faults.py', 'run', choice, '--jobs', '3'])
        self.assertEqual({test.runs for entry in need.call_args.args[0] for test in entry.tests}, {'native', 'vdev'})

    def test_a_missing_toolchain_makes_it_unavailable_or_takes_the_jobs_image(self):
        with mock.patch.object(faults, 'need_toolchains', side_effect=config.Unavailable('no compiler')), \
                self.assertRaisesRegex(config.Unavailable, 'no compiler'):
            plans.plan_faults('--changed')('1')
        image = next(spec.key for spec in ci_images.CI_IMAGES if 'faults' in spec.jobs)
        self.assertEqual(containers.IMAGES['faults'], image)


class CiJobTest(unittest.TestCase):
    def test_the_job_knows_the_commit_before_and_the_dependencies(self):
        text = (config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8')
        job = re.search(r'\n  faults:\n(.*?)(?=\n  [a-z][\w-]*:\n|\Z)', text, re.S).group(1)
        self.assertIn('fetch-depth: 2 ', job)
        self.assertIn(f'{faults.BASE_VARIABLE}: HEAD^1 ', job)
        self.assertIn('python3 tools/validate.py --only faults\n', job)
        self.assertIn('DRIVELINK_DEPS_CACHE: ${{', job)


class WorkflowTest(NightlyWorkflowTests, unittest.TestCase):
    FILES = FILES

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.ci = yaml.safe_load((config.ROOT / '.github/workflows/ci.yml').read_text(encoding='utf-8'))['jobs']

    def test_it_runs_the_whole_catalog_in_the_jobs_image_within_an_hour(self):
        job = self.jobs['faults']
        self.assertEqual(job['timeout-minutes'], 60)
        self.assertEqual(job['container'], '${{ needs.images.outputs.image-host }}')
        self.assertEqual(self.ci['faults']['container'], '${{ needs.changes.outputs.image-host }}')
        self.assertTrue(any('validate.py --only faults-all' in step.get('run', '') for step in job['steps']))

    def test_it_reads_the_caches_of_the_job_in_ci_yml_and_saves_none(self):
        def caches(job):
            return [(step['uses'], {name: value.replace('needs.images', 'needs.changes') for name, value in step['with'].items()})
                    for step in job['steps'] if 'cache' in step.get('uses', '')]
        self.assertEqual(caches(self.jobs['faults']), caches(self.ci['faults']))
        self.assertEqual([uses.partition('@')[0] for uses, _ in caches(self.jobs['faults'])],
                         ['./.github/actions/ccache', 'actions/cache/restore'])

    def test_it_runs_each_night_and_keeps_an_issue_of_its_own(self):
        self.assertEqual(set(self.on), {'schedule', 'workflow_dispatch', 'pull_request'})
        self.assertEqual(self.on['schedule'], [{'cron': '41 4 * * *'}])
        self.assertIn('--label nightly-faults ', self.jobs['issue']['steps'][-1]['run'])


if __name__ == '__main__':
    unittest.main()
