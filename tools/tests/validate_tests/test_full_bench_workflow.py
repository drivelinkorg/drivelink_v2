"""The workflow .github/workflows/full-bench.yml. tools/tests/test_full_bench.py tests what it runs."""
import unittest

from ._nightly import NightlyWorkflowTests


class FullBenchWorkflowTest(NightlyWorkflowTests, unittest.TestCase):
    FILES = ('.github/workflows/full-bench.yml', 'tools/full_bench.py', 'tools/hilrun/full_bench.py')

    def test_only_the_issue_job_posts(self):
        posts = {name: any('--post' in step.get('run', '') for step in job['steps']) for name, job in self.jobs.items()}
        self.assertEqual(posts, {'count': False, 'issue': True})

    def test_each_job_has_the_whole_history(self):
        for job in self.jobs.values():
            self.assertEqual(job['steps'][0]['with']['fetch-depth'], 0)


if __name__ == '__main__':
    unittest.main()
