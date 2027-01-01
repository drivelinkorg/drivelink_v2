"""tools/pr.py: each command's requests and output, with a fake GitHub."""
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import github_rest
import pr


def pull(number=7, **changes):
    return {'number': number, 'state': 'open', 'draft': True, 'merged_at': None, 'title': 'A title',
            'html_url': f'https://github.com/o/r/pull/{number}', 'body': 'Text.', 'labels': [],
            'head': {'ref': 'topic', 'sha': 'a' * 40}, 'base': {'ref': 'main'}, **changes}


class FakeGitHub:
    """Answers GETs from `data` and records every write."""

    repo = 'o/r'

    def __init__(self, *pulls, **data):
        self.pulls = {item['number']: item for item in pulls}
        self.data = data
        self.writes, self.gh_calls, self.gh_answer = [], [], (0, '', '')

    def get(self, path, params=None, accept=None):
        if accept:
            return types.SimpleNamespace(data=self.data['diff'])
        if path.endswith('/check-runs'):
            return self.page('check_runs', self.data['runs'], params)
        if path == 'actions/runs':
            assert params['head_sha'] == 'a' * 40, params
            return self.page('workflow_runs', self.data.get('workflows', []), params)
        return types.SimpleNamespace(data=dict(self.pulls[int(path.split('/')[1])]))

    @staticmethod
    def page(key, items, params, size=2):
        start = (params['page'] - 1) * size
        return types.SimpleNamespace(data={'total_count': len(items), key: items[start:start + size]})

    def pages(self, path, params=None):
        if path == 'pulls':
            assert params['head'] == 'o:topic', params
            return iter([item for item in self.pulls.values() if params['state'] in ('all', item['state'])])
        return iter(self.data[path.rsplit('/', 1)[1]])

    def write(self, method, path, body):
        self.writes.append((method, path, body))
        if path.endswith('/ccr/ready_for_review'):
            if self.data.get('refused'):
                raise github_rest.Refused('not permitted (HTTP 403)', 403)
            self.pulls[int(path.split('/')[1])]['draft'] = False
        return types.SimpleNamespace(data=pull(8, draft=(body or {}).get('draft', True)))

    def post(self, path, body):
        return self.write('POST', path, body)

    def patch(self, path, body):
        return self.write('PATCH', path, body)

    def run(self, args, text=None):
        self.gh_calls.append(args)
        if not self.gh_answer[0]:
            self.pulls[int(args[2])]['draft'] = False
        return self.gh_answer


def run(number, status, conclusion, name=None, suite=None):
    return {'id': number, 'name': name or f'job {number}', 'status': status, 'conclusion': conclusion,
            'html_url': f'https://x/{number}', 'check_suite': suite and {'id': suite}}


class PrTest(unittest.TestCase):
    def setUp(self):
        for patch in (mock.patch.object(pr, 'current_branch', return_value='topic'), mock.patch.dict(os.environ)):
            patch.start()
            self.addCleanup(patch.stop)
        os.environ.pop('CLAUDE_CODE_REMOTE', None)

    def main(self, github, *argv):
        out, error = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(error):
            code = pr.main(list(argv), github)
        return code, out.getvalue() + error.getvalue()

    def body_file(self, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / 'body.md'
        path.write_text(text, encoding='utf-8')
        return str(path)

    def test_state(self):
        for changes, expected in (({}, 'draft'), ({'draft': False}, 'ready'), ({'state': 'closed'}, 'closed'),
                                  ({'state': 'closed', 'merged_at': 'x'}, 'merged')):
            self.assertEqual(pr.state(pull(**changes)), expected)

    def test_find(self):
        github = FakeGitHub(pull(7), pull(6, state='closed'))
        self.assertEqual(self.main(github, 'find')[1],
                         '#7 draft  A title  https://github.com/o/r/pull/7\n')
        self.assertIn('#6 closed', self.main(github, 'find', 'topic', '--state', 'all')[1])
        self.assertEqual(self.main(FakeGitHub(), 'find'), (0, 'no open PR from topic\n'))

    def test_without_a_number_the_open_pr_of_the_branch_is_meant(self):
        self.assertEqual(self.main(FakeGitHub(pull(7), pull(6, state='closed')), 'body'), (0, 'Text.'))
        for pulls in ((), (pull(6), pull(7))):
            code, out = self.main(FakeGitHub(*pulls), 'body')
            self.assertEqual(code, 1)
            self.assertIn('name the PR', out)

    def test_body_is_an_exact_copy_but_for_crlf(self):
        self.assertEqual(self.main(FakeGitHub(pull(body='a\r\nb\n')), 'body', '7'), (0, 'a\nb\n'))
        self.assertEqual(self.main(FakeGitHub(pull(body=None)), 'body', '7'), (0, ''))

    def test_view(self):
        github = FakeGitHub(pull(labels=[{'name': 'ci:full'}]),
                            commits=[{'sha': 'b' * 40, 'commit': {'message': 'First line\n\nMore'}}],
                            files=[{'status': 'added', 'additions': 3, 'deletions': 1, 'filename': 'x.py'}])
        _, out = self.main(github, 'view', '7')
        for text in ('topic (aaaaaaaaaaaa) into main', 'labels: ci:full', 'bbbbbbbbbbbb First line\n',
                     'added    +3 -1  x.py', '\nText.\n'):
            self.assertIn(text, out)

    def test_diff(self):
        self.assertEqual(self.main(FakeGitHub(pull(), diff='+1\n'), 'diff', '7'), (0, '+1\n'))
        self.assertEqual(self.main(FakeGitHub(pull(), diff=None), 'diff', '7'), (0, ''))

    def test_checks_read_every_page_and_name_what_failed(self):
        github = FakeGitHub(pull(), runs=[run(1, 'completed', 'success'), run(2, 'completed', 'skipped'),
                                          run(3, 'in_progress', None), run(4, 'completed', 'success'),
                                          run(5, 'completed', 'failure')])
        _, out = self.main(github, 'checks', '7')
        self.assertIn('1 failed, 1 running or queued, 2 passed, 1 skipped, 0 cancelled', out)
        self.assertIn('job 5  https://x/5', out)
        self.assertIn('pr.py log 5', out)
        self.assertIn('in_progress job 3', out)
        self.assertNotIn('job 1', out)

    def test_checks_count_the_newest_run_of_a_job(self):
        github = FakeGitHub(pull(), runs=[
            run(12, 'completed', 'skipped', 'tests'), run(11, 'completed', 'success', 'tests'),
            run(1, 'completed', 'failure', 'tests'), run(2, 'completed', 'failure', 'Draft checks'),
            run(3, 'completed', 'skipped', 'ros'), run(13, 'in_progress', None, 'CI passed'),
            run(14, 'completed', 'success', 'No CI for this label')])
        _, out = self.main(github, 'checks', '7')
        self.assertIn('0 failed, 1 running or queued, 1 passed, 1 skipped', out)
        self.assertNotIn('Draft checks', out)
        self.assertIn('  CI passed: in_progress', out)

    def test_checks_tell_the_same_job_of_two_workflows_apart(self):
        github = FakeGitHub(
            pull(),
            workflows=[{'check_suite_id': 51, 'name': 'CI'}, {'check_suite_id': 52, 'name': 'Nightly'},
                       {'check_suite_id': 53, 'name': 'CI'}],   # the draft's run and the ready run
            runs=[run(1, 'completed', 'failure', 'Lint', 51), run(2, 'completed', 'cancelled', 'Faults', 51),
                  run(3, 'completed', 'failure', 'Faults', 52), run(4, 'completed', 'success', 'Faults', 53),
                  run(5, 'completed', 'success', 'Lint', 53), run(6, 'completed', 'success', 'CI passed', 53)])
        _, out = self.main(github, 'checks', '7')
        self.assertIn('1 failed, 0 running or queued, 3 passed, 0 skipped, 0 cancelled', out)
        self.assertIn('failed   Faults (Nightly)  https://x/3', out)

    def test_a_body_that_is_not_utf8_is_refused(self):
        path = self.body_file('')
        Path(path).write_bytes('Größe'.encode('cp1252'))
        github = FakeGitHub(pull())
        code, out = self.main(github, 'edit', '7', '--body-file', path)
        self.assertEqual((code, github.writes), (1, []))
        self.assertIn('is not UTF-8', out)

    def test_log_prints_the_end_as_plain_text(self):
        text = '\ufeff2026-12-24T16:00:00.1234567Z one\r\n2026-12-24T16:00:01.1Z \x1b[31mtwo\x1b[0m\r\n2026-12-24T16:00:02.1Z three\r\n'
        refusal = (1, '', 'the response contains terminal escape sequences; pass --allow-escape-sequences to output it anyway')
        for answers in ([(0, text, '')], [refusal, (0, text, '')]):
            with self.subTest(calls=len(answers)):
                github, calls = FakeGitHub(), []
                github.run = lambda args, calls=calls, answers=answers: (calls.append(args), answers[len(calls) - 1])[1]
                self.assertEqual(self.main(github, 'log', '5', '--lines', '2'), (0, 'two\nthree\n'))
                self.assertEqual(calls[0], ['api', 'repos/o/r/actions/jobs/5/logs'])
        github.run = lambda args: (1, '', 'HTTP 404')
        self.assertEqual(self.main(github, 'log', '5')[0], 1)

    def test_create(self):
        github = FakeGitHub()
        code, out = self.main(github, 'create', '--title', 'T', '--body-file', self.body_file('Größe'), '--draft')
        self.assertEqual((code, github.writes), (0, [('POST', 'pulls', {
            'title': 'T', 'body': 'Größe', 'base': 'main', 'head': 'topic', 'draft': True})]))
        self.assertIn('#8 draft', out)

    def test_edit_sends_only_what_was_given(self):
        github = FakeGitHub(pull())
        self.main(github, 'edit', '7', '--body-file', self.body_file('New'))
        self.main(github, 'edit', '7', '--add-label', 'ci:full')
        self.assertEqual(github.writes, [('PATCH', 'pulls/7', {'body': 'New'}),
                                         ('POST', 'issues/7/labels', {'labels': ['ci:full']})])
        self.assertEqual(self.main(github, 'edit', '7')[0], 1)

    def test_ready_on_a_pc_uses_gh(self):
        github = FakeGitHub(pull())
        code, out = self.main(github, 'ready')
        self.assertEqual((code, github.writes), (0, []))
        self.assertEqual(github.gh_calls, [['pr', 'ready', '7', '--repo', 'o/r']])
        self.assertIn('#7 ready', out)
        self.main(github, 'ready')  # ready already: nothing to do
        self.assertEqual(len(github.gh_calls), 1)

    def test_ready_in_a_cloud_session_uses_the_proxys_route(self):
        os.environ['CLAUDE_CODE_REMOTE'] = 'true'
        github = FakeGitHub(pull())
        self.assertEqual(self.main(github, 'ready')[0], 0)
        self.assertEqual(github.writes, [('POST', 'pulls/7/ccr/ready_for_review', {})])
        self.assertEqual(github.gh_calls, [])

    def test_a_refused_ready_asks_for_the_user(self):
        os.environ['CLAUDE_CODE_REMOTE'] = 'true'
        code, out = self.main(FakeGitHub(pull(), refused=True), 'ready')
        self.assertEqual(code, 1)
        self.assertIn('Ask the user to press "Ready for review" on https://github.com/o/r/pull/7', out)
        os.environ.pop('CLAUDE_CODE_REMOTE')
        github = FakeGitHub(pull())
        github.gh_answer = (1, '', 'HTTP 403')
        self.assertEqual(self.main(github, 'ready')[0], 1)


if __name__ == '__main__':
    unittest.main()
