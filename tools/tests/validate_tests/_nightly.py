"""What the nightly workflows with a tracking issue have in common: when a pull request runs them, and what may write."""
import subprocess

import yaml

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
from validation import config


class NightlyWorkflowTests:
    """Mixed into a unittest.TestCase that names the workflow's `FILES`, its own file first."""
    FILES = ()

    @classmethod
    def setUpClass(cls):
        cls.workflow = yaml.safe_load((config.ROOT / cls.FILES[0]).read_text(encoding='utf-8'))
        cls.on = cls.workflow[True]  # YAML 1.1 reads the key `on` as true
        cls.jobs = cls.workflow['jobs']

    def test_a_pull_request_runs_it_only_for_its_own_files(self):
        self.assertEqual(sorted(self.on['pull_request']['paths']), sorted(self.FILES))
        listed = subprocess.run(['git', 'ls-files', '--cached', '--others', '--exclude-standard', *self.FILES], cwd=config.ROOT,
                                capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(sorted(listed), sorted(self.FILES))

    def test_a_pull_request_posts_nothing(self):
        self.assertIn("github.event_name != 'pull_request'", self.jobs['issue']['if'])
        self.assertIn("github.ref == 'refs/heads/main'", self.jobs['issue']['if'])

    def test_only_the_issue_job_can_write(self):
        self.assertEqual(self.workflow['permissions'], {'contents': 'read'})
        for name, job in self.jobs.items():
            writes = [scope for scope, access in job.get('permissions', {}).items() if access == 'write']
            self.assertEqual(writes, ['issues'] if name == 'issue' else [])
        self.assertEqual(set(self.jobs['issue']['needs']), set(self.jobs) - {'issue'})
