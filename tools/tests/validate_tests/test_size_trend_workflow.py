"""The workflow .github/workflows/size-trend.yml: what it builds, its caches, and when it posts.
tools/tests/test_size_trend.py tests tools/size_trend.py."""
import subprocess
import unittest

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
import size_trend
from validation import ci_affected, ci_images, config

FILES = ['.github/workflows/size-trend.yml', 'cmake/DriveLinkWarnings.cmake', 'tools/size_trend.py']
CACHE = './.github/actions/ccache'


def load(name):
    return yaml.safe_load((config.ROOT / '.github/workflows' / name).read_text(encoding='utf-8'))


def cache_inputs(job):
    [step] = [step for step in job['steps'] if step.get('uses') == CACHE]
    return step['with']


class SizeTrendWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflow = load('size-trend.yml')
        cls.jobs = cls.workflow['jobs']
        cls.build = cls.jobs['build']
        cls.cells = cls.build['strategy']['matrix']['include']
        cls.ci = load('ci.yml')['jobs']

    def test_it_builds_and_measures_every_image(self):
        folders = [folder for cell in self.cells for folder in cell['folders'].split()]
        self.assertEqual(sorted(folders), sorted({image.folder for image in size_trend.IMAGES}))
        for cell in self.cells:
            # The checks are some of those of its job in ci.yml, which has their toolchain.
            self.assertLessEqual(set(cell['checks'].split()), set(ci_affected.CI_JOBS[cell['job']].checks))
        commands = [step.get('run', '') for step in self.build['steps']]
        self.assertTrue(any('validate.py --only $CHECKS' in command for command in commands))
        self.assertTrue(any('size_trend.py measure $FOLDERS ' in command for command in commands))

    def test_each_cell_has_the_image_and_reads_the_cache_of_its_job_in_ci_yml(self):
        self.assertIn(f"matrix.idf && '{self.ci['aux-s3']['container']}' || needs.images.outputs.image-arm", self.build['container'])
        self.assertEqual({spec.profile for spec in ci_images.CI_IMAGES if spec.key == 'image-arm'}, {'arm'})
        mine = cache_inputs(self.build)
        for cell in self.cells:
            theirs = cache_inputs(self.ci[cell['job']])
            container = self.ci[cell['job']]['container']
            self.assertEqual(cell['idf'], container == self.ci['aux-s3']['container'])
            self.assertIn('espressif/idf' if cell['idf'] else 'image-arm', container)
            for name, value in mine.items():
                if value.startswith('${{ matrix.'):
                    value = cell.get(value[len('${{ matrix.'):-len(' }}')], '')
                wanted = theirs.get(name, {'toolchain-file': '', 'idf': 'false'}.get(name))
                self.assertEqual(str(value).lower() if name == 'idf' else value, wanted, (cell['name'], name))
            self.assertLessEqual(set(theirs), set(mine))

    def test_it_saves_no_cache(self):
        self.assertEqual([step['uses'] for job in self.jobs.values() for step in job['steps']
                          if 'cache' in step.get('uses', '')], [CACHE])

    def test_a_pull_request_runs_it_only_for_its_own_files(self):
        on = self.workflow[True]   # YAML 1.1 reads the key `on` as true
        self.assertEqual(set(on), {'schedule', 'workflow_dispatch', 'pull_request'})
        self.assertEqual(on['pull_request'], {'paths': FILES})
        listed = subprocess.run(['git', 'ls-files', '--cached', '--others', '--exclude-standard', *FILES], cwd=config.ROOT,
                                capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(sorted(listed), FILES)

    def test_only_the_last_job_can_write_and_it_posts_on_main_only(self):
        self.assertEqual(self.workflow['permissions'], {'contents': 'read'})
        writes = {name: [scope for scope, access in job.get('permissions', {}).items() if access == 'write']
                  for name, job in self.jobs.items()}
        self.assertEqual(writes, {'images': [], 'build': [], 'issue': ['issues']})
        issue = self.jobs['issue']
        self.assertEqual(issue['env']['POST_ISSUE'],
                         "${{ github.event_name != 'pull_request' && github.ref == 'refs/heads/main' }}")
        runs = {step.get('if'): step['run'] for step in issue['steps'] if 'size_trend.py' in step.get('run', '')}
        self.assertEqual({condition: '--post' in run for condition, run in runs.items()},
                         {"env.POST_ISSUE == 'true'": True, "env.POST_ISSUE != 'true'": False})

    def test_the_last_job_also_runs_after_a_failed_build(self):
        self.assertEqual(self.jobs['issue']['needs'], ['images', 'build'])
        self.assertEqual(self.jobs['issue']['if'], 'always() && !cancelled()')
        self.assertFalse(self.build['strategy']['fail-fast'])
        for step in self.build['steps']:
            self.assertNotIn('continue-on-error', step)   # the run is red then
        # The images that were built are measured all the same.
        after = self.build['steps'][[step.get('name') for step in self.build['steps']].index('Measure'):]
        self.assertEqual([step.get('if') for step in after], ['${{ !cancelled() }}'] * 2)


if __name__ == '__main__':
    unittest.main()
