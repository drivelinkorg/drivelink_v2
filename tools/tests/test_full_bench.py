"""When a full bench run is due, its row and its issue: tools/full_bench.py, in a made-up repository."""
import copy
import datetime
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import full_bench as tool
from hilrun import full_bench
from hilrun.full_bench import Run, Status
from validation import config

FIRMWARE = 'firmware/components/core/src/value.cpp'
LOG = '# Hardware log\n\n| Date | Step | What was run | Result |\n|---|---|---|---|\n'
DAY = datetime.date(2027, 1, 1)
COMMIT = 'a' * 40


def report(kind='esp32s3', sha=COMMIT, **run):
    target = {'esp32s3': 's3', 'h723': 'h723'}[kind]
    return dict(verdict='pass', boards=dict(main={}), tests=[dict(id='test_a.py::test_a', image='normal', verdict='pass')], run={**dict(
        id=f'20270101-100000-{target}', board_kind=kind, target=target, groups=['everything'],
        filters=dict(only=None, generic=False, long=False, ids=None, failed=False, changed=None),
        git=dict(sha=sha, branch='main', dirty=False), ended='2027-01-01T11:00:00+00:00'), **run})


class CountTests(unittest.TestCase):
    """main as a history of merges."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        root = patch.object(config, 'ROOT', self.root)
        root.start()
        self.addCleanup(root.stop)
        self.git('init', '-q', '-b', 'main')
        self.log = LOG
        self.start = self.commit({full_bench.LOG: LOG, FIRMWARE: '0'}, 'start')
        start = patch.object(full_bench, 'START', self.start)
        start.start()
        self.addCleanup(start.stop)
        self.number = 0

    def git(self, *args):
        who = {f'GIT_{role}_{field}': 'x@example.invalid' for role in ('AUTHOR', 'COMMITTER') for field in ('NAME', 'EMAIL')}
        return subprocess.run(['git', '-c', 'commit.gpgsign=false', '-c', 'core.autocrlf=false', *args], cwd=self.root,
                              check=True, capture_output=True, text=True, env={**os.environ, **who}).stdout.strip()

    def commit(self, files, message):
        for name, text in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding='utf-8', newline='\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', message)
        return self.git('rev-parse', 'HEAD')

    def merge(self, *paths, row=None):
        """Merge a PR that changes these paths and perhaps adds a row to the log. Returns its merge commit."""
        self.number += 1
        files = {path: str(self.number) for path in paths}
        if row:
            self.log = self.log.replace('|---|---|---|---|\n', f'|---|---|---|---|\n{row}\n')
            files[full_bench.LOG] = self.log
        self.git('switch', '-q', '-c', f'pr{self.number}')
        self.commit(files, 'work')
        self.git('switch', '-q', 'main')
        self.git('merge', '-q', '--no-ff', '-m', f'Merge pull request #{self.number} from x/pr{self.number}', f'pr{self.number}')
        return self.git('rev-parse', 'HEAD')

    def status(self, today=DAY):
        return full_bench.status(today, 'main')

    def full_run(self, commit, day='2027-01-01', verdict='pass'):
        return f'| {day} | Full bench run | `{commit}` of main: s3 everything x | {verdict} (every case) |'

    def test_what_counts_as_a_pr_that_skipped_the_bench(self):
        self.merge(FIRMWARE)                                                      # 1
        self.merge('docs/x.md', 'host/cli/src/main.cpp', 'tools/hil.py')          # 2: no firmware
        self.merge(FIRMWARE, row='| 2027-01-01 | HIL s3 core | x | pass |')       # 3: it had a run
        self.merge('aux_controller/common/src/watchdog.cpp')                      # 4
        self.merge('firmware/components/core/README.md', 'firmware/test/native/tests/test_core.cpp',
                   'firmware/test/uart_comm/smoke_core.py', 'firmware/components/i2c_sim/src/bus.cpp',
                   'aux_controller/targets/stm32f411/notices/notices.json')       # 5: in no image
        self.merge('protocol/defs/diag_codes.yaml', 'vendor/freertos_kernel/tasks.c')  # 6
        self.log = self.log.replace('# Hardware log', '# The hardware log')
        self.merge(FIRMWARE, full_bench.LOG)                                      # 7: another edit of the log is no row
        self.log = self.log.replace('| x | pass |', '| y | pass |')
        self.merge(FIRMWARE, full_bench.LOG)                                      # 8: a corrected row is no new one
        self.commit({FIRMWARE: 'squashed'}, 'Some fix (#77)')
        self.commit({FIRMWARE: 'named'}, 'Undo (#77) in part (#78)')
        self.commit({'docs/x.md': 'squashed'}, 'Some text (#79)')
        pushed = self.commit({FIRMWARE: 'pushed'}, 'A commit without a PR')
        self.assertEqual(self.status().skipped, ('#1', '#4', '#6', '#7', '#8', '#77', '#78', pushed[:8]))
        commits = full_bench.main_commits('main')
        self.assertIn(self.git('rev-parse', 'main^'), commits)
        self.assertNotIn(self.git('rev-parse', 'pr1'), commits)

    def test_without_a_full_run_the_count_starts_with_the_rule_and_the_first_pr_makes_one_due(self):
        self.assertEqual((self.status().last, self.status().due), (None, False))
        self.merge(FIRMWARE)
        found = self.status()
        self.assertEqual((found.last, found.skipped, found.due), (None, ('#1',), True))
        self.assertIn('None has passed yet, and 1 merged PR skipped the bench', found.text)

    def test_a_full_run_starts_the_count_again_from_the_commit_it_tested(self):
        self.merge(FIRMWARE)
        tested = self.merge(FIRMWARE)
        self.merge(FIRMWARE)     # merged after the run's commit and before its row
        self.merge('docs/x.md', row=self.full_run(tested))
        found = self.status()
        self.assertEqual((found.last, found.skipped, found.due), (Run(DAY, tested), ('#3',), False))
        self.assertIn('It is due with 10, or on 2027-01-15', found.text)

    def test_a_failed_full_run_changes_nothing(self):
        self.merge(FIRMWARE)
        tested = self.merge('docs/x.md', row=self.full_run(self.start, '2026-12-31'))
        self.merge('docs/y.md', row=self.full_run(tested, verdict='fail'))
        self.merge('docs/z.md', row='| 2027-01-01 | HIL s3 everything | x, aaaaaaa | fail (1 fail, 67 pass) |')
        self.assertEqual(self.status().last.commit, self.start)
        self.assertEqual(self.status().skipped, ('#1',))

    def test_the_newest_run_counts(self):
        rows = '\n'.join(self.full_run(letter * 40, day) for letter, day in (('c', '2027-01-03'), ('b', '2027-01-03'), ('d', '2027-01-02')))
        self.assertEqual(full_bench.last_run(rows), Run(datetime.date(2027, 1, 3), 'c' * 40))

    def test_an_unknown_main_says_what_git_said(self):
        with self.assertRaisesRegex(RuntimeError, 'git show failed: .*gone'):
            full_bench.status(DAY, 'gone')


class DueTests(unittest.TestCase):
    def due(self, prs, days):
        return Status(Run(DAY, COMMIT), tuple(map(str, range(prs))), DAY + datetime.timedelta(days=days)).due

    def test_ten_prs_or_fourteen_days_with_one(self):
        self.assertEqual([self.due(9, 0), self.due(10, 0), self.due(1, 13), self.due(1, 14), self.due(0, 14), self.due(0, 400)],
                         [False, True, False, True, False, False])


class RecordTests(unittest.TestCase):
    def refusals(self, *reports):
        return '; '.join(full_bench.refusals(reports or (report(), report('h723')), {COMMIT}))

    def test_two_runs_that_passed(self):
        self.assertEqual(self.refusals(), '')
        again = report('h723')
        again['verdict'] = again['tests'][0]['verdict'] = 'pass-after-rerun'
        again['tests'][0]['rerun'] = True
        self.assertEqual(self.refusals(report(), again), '')
        again['boards']['aux'] = {}  # a run of the H723 with its aux is none of the H723
        self.assertIn('one run of each main', self.refusals(report(), again))
        folders = {'20270101-100000-s3': 'C:/runs/s3', '20270101-100000-h723': 'C:/runs/h723'}
        row = full_bench.row([again, report()], folders)
        self.assertEqual(row, f'| 2027-01-01 | Full bench run | `{COMMIT}` of main: s3 everything 20270101-100000-s3, '
                              'h723 everything 20270101-100000-h723. No main and aux pair ran | pass (every case: s3 1, '
                              'h723 1 with 1 after a rerun). Evidence: `C:/runs/s3/report.json`, `C:/runs/h723/report.json` |')
        self.assertEqual(full_bench.last_run(row), Run(DAY, COMMIT))

    def test_what_is_no_full_run(self):
        changed = copy.deepcopy(report())
        changed['run']['filters']['only'] = 'test_a'
        failed, deferred, empty = (copy.deepcopy(report()) for _ in range(3))
        failed['verdict'] = failed['tests'][0]['verdict'] = 'fail'
        deferred['tests'][0]['verdict'] = 'deferred'   # the verdict of the run can still be a pass
        empty['tests'] = []
        for first, message in (
                (report('h723'), 'one run of each main'), (report(sha='b' * 40), 'different commits'),
                (report(sha='b' * 40), 'no commit of origin/main'), (report(groups=['core']), 'no run of `everything`'),
                (changed, 'no run of `everything`'), (report(git=dict(sha=COMMIT, dirty=True)), 'uncommitted changes'),
                (failed, 'test_a.py::test_a@normal fail'), (deferred, 'test_a.py::test_a@normal deferred'),
                (empty, 'did not pass every case')):
            with self.subTest(message):
                self.assertIn(message, self.refusals(first, report('h723')))


class FakeGitHub:
    def __init__(self, body=None):
        self.issue = None if body is None else dict(number=5, body=body)
        self.calls = []

    def open_issue(self, label):
        assert label == tool.LABEL
        return self.issue

    def post(self, path, body):
        self.calls.append((path, body))
        return SimpleNamespace(data=dict(number=5))

    def patch(self, path, body):
        self.calls.append((path, body))
        self.issue['body'] = body['body']


class IssueTests(unittest.TestCase):
    LATER = datetime.date(2027, 2, 1)

    def paths(self, github, status):
        github.calls.clear()
        tool.issue(github, status, True)
        return [path for path, _ in github.calls]

    def test_the_first_night_opens_the_issue(self):
        github = FakeGitHub()
        self.assertEqual(self.paths(github, Status(None, ('#7',), DAY)), ['issues'])
        opened = github.calls[0][1]
        self.assertEqual((opened['title'], opened['labels']), (tool.TITLE, ['full-bench']))
        self.assertIn('- #7\n', opened['body'])

    def test_one_comment_each_time_a_run_becomes_due(self):
        first, second = Run(DAY, COMMIT), Run(self.LATER, 'b' * 40)
        github = FakeGitHub('')
        edit, both = ['issues/5'], ['issues/5/comments', 'issues/5']
        for status, paths in (
                (Status(first, ('#1',), DAY), edit), (Status(first, ('#1',), self.LATER), both), (Status(first, ('#1', '#2'), self.LATER), edit),
                (Status(second, (), self.LATER), edit), (Status(second, tuple(map(str, range(10))), self.LATER), both),
                (Status(second, tuple(map(str, range(11))), self.LATER), edit)):
            with self.subTest(status.text):
                self.assertEqual(self.paths(github, status), paths)
                self.assertIn(status.text, github.issue['body'])

    def test_without_post_nothing_is_asked_or_written(self):
        with patch('builtins.print') as shown:
            self.assertEqual(tool.issue(None, Status(None, (), DAY), False), 'not posted')
        self.assertIn('not due', shown.call_args[0][0])


if __name__ == '__main__':
    unittest.main()
