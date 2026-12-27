"""tools/ci_result.py: when CI passed, and the issue for a red main with a fake GitHub."""
import io
import json
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import ci_result
from github_rest import GitHub, Refused, Response

OLD, NEW = 'a' * 40, 'b' * 40
NIGHTLY_GREEN = (('images', 'success'), ('Native', 'success'))
NIGHTLY_ISSUE = {'number': 7, 'body': f'text\n<!-- red since {OLD} 40 -->'}


def needs(**results):
    return {job.replace('_', '-'): {'result': result} for job, result in {'changes': 'success', **results}.items()}


class GateTest(unittest.TestCase):
    def test_selected_jobs_passed_and_the_others_were_skipped(self):
        self.assertEqual(ci_result.gate_problems(needs(docs='success', ros='skipped'), {'docs': True, 'ros': False}), [])
        self.assertEqual(ci_result.gate_problems(needs(docs='skipped'), {'docs': False}), [])

    def test_a_failed_or_cancelled_job_fails_the_gate(self):
        for result in ('failure', 'cancelled'):
            self.assertEqual(ci_result.gate_problems(needs(docs=result), {'docs': True}), [f'docs: {result}'])
        # An image job isn't selected by name, but its failure counts.
        self.assertEqual(ci_result.gate_problems(needs(docs='success', images='failure'), {'docs': True}),
                         ['images: failure'])

    def test_a_selected_job_that_was_skipped_or_is_missing_fails_the_gate(self):
        self.assertEqual(ci_result.gate_problems(needs(linux_install='skipped'), {'linux-install': True}),
                         ['linux-install: selected, but skipped'])
        self.assertEqual(ci_result.gate_problems(needs(), {'docs': True}), ['docs: selected, but missing'])

    def test_without_a_selection_the_gate_fails(self):
        for result in ('failure', 'cancelled', 'skipped'):
            self.assertEqual(len(ci_result.gate_problems(needs(changes=result), None)), 1)
        self.assertEqual(len(ci_result.gate_problems(needs(), None)), 1)

    def test_the_command_reads_the_environment(self):
        for result, code, text in (('success', 0, '1 selected jobs passed'), ('failure', 1, '::error::docs: failure')):
            env = {'NEEDS': json.dumps(needs(docs=result)), 'SELECTED': json.dumps({'jobs': {'docs': True, 'ros': False}})}
            with mock.patch.dict('os.environ', env), mock.patch('sys.stdout', io.StringIO()) as out:
                self.assertEqual(ci_result.main(['gate']), code)
            self.assertIn(text, out.getvalue())
        env = {'NEEDS': json.dumps(needs(changes='failure')), 'SELECTED': ''}
        with mock.patch.dict('os.environ', env), mock.patch('sys.stdout', io.StringIO()):
            self.assertEqual(ci_result.main(['gate']), 1)

    def test_only_a_cancelled_draft_run_passes_without_a_result(self):
        selected = json.dumps({'jobs': {'docs': True}})
        for draft, results, run, code in (
                ('true', {'docs': 'cancelled'}, selected, 0),
                ('true', {'changes': 'cancelled', 'docs': 'skipped'}, '', 0),
                ('true', {'docs': 'cancelled', 'dup': 'failure'}, selected, 1),
                ('true', {'docs': 'skipped'}, selected, 1),
                ('false', {'docs': 'cancelled'}, selected, 1),
                ('', {'docs': 'cancelled'}, selected, 1)):
            env = {'NEEDS': json.dumps(needs(**results)), 'SELECTED': run, 'DRAFT': draft}
            with mock.patch.dict('os.environ', env), mock.patch('sys.stdout', io.StringIO()):
                self.assertEqual(ci_result.main(['gate']), code, (draft, results))


class FakeGitHub:
    repo = 'o/r'
    open_issue = GitHub.open_issue  # over the pages() below

    def __init__(self, jobs, issues=(), conclusion=None, head=NEW, label='main-broken', runs=()):
        self.label = label
        self.runs = list(runs)
        self.jobs = [{'name': name, 'conclusion': result, 'html_url': f'https://github.com/o/r/job/{name}'}
                     for name, result in jobs]
        self.issues = list(issues)
        self.run = {'head_sha': NEW, 'conclusion': conclusion, 'workflow_id': 3}
        self.head = head
        self.writes = []

    def get(self, path, params=None):
        if path == 'commits/main':
            return Response(200, {}, {'sha': self.head})
        if path == 'actions/workflows/3/runs':
            assert params['branch'] == 'main'
            return Response(200, {}, {'workflow_runs': self.runs})
        if path.endswith('/jobs'):
            start = (params['page'] - 1) * 2  # two jobs a page, to test paging
            return Response(200, {}, {'total_count': len(self.jobs), 'jobs': self.jobs[start:start + 2]})
        return Response(200, {}, self.run)

    def pages(self, path, params):
        assert (path, params) == ('issues', {'labels': self.label, 'state': 'open'})
        return iter(self.issues)

    def post(self, path, body):
        self.writes.append(('POST', path, body))
        return Response(201, {}, {'number': 7})

    def patch(self, path, body):
        self.writes.append(('PATCH', path, body))
        return Response(200, {}, {})


RED = [('docs', 'success'), ('Host tests', 'failure'), ('ros', 'cancelled'), ('CI passed', 'failure'), ('Issue', None)]
GREEN = [('docs', 'success'), ('ros', 'skipped'), ('CI passed', 'success'), ('Issue', None)]


class MainIssueTest(unittest.TestCase):
    def test_a_red_run_opens_an_issue_with_the_failed_jobs(self):
        github = FakeGitHub(RED)
        self.assertEqual(ci_result.main_issue(github, 50), 'opened issue 7')
        [(method, path, body)] = github.writes
        self.assertEqual((method, path, body['labels']), ('POST', 'issues', ['main-broken']))
        self.assertIn('- [Host tests](https://github.com/o/r/job/Host tests)', body['body'])
        self.assertIn('[ros]', body['body'])
        self.assertNotIn('[docs]', body['body'])
        self.assertNotIn('[CI passed]', body['body'])
        self.assertIn(NEW, body['body'])
        self.assertIn('/actions/runs/50', body['body'])

    def test_a_second_red_run_edits_it_and_keeps_the_first_red_commit(self):
        issue = {'number': 7, 'body': f'text\n<!-- red since {OLD} 40 -->'}
        github = FakeGitHub(RED, [{'number': 9, 'body': '', 'pull_request': {}}, issue])
        self.assertEqual(ci_result.main_issue(github, 50), 'updated issue 7')
        [(method, path, body)] = github.writes
        self.assertEqual((method, path, list(body)), ('PATCH', 'issues/7', ['body']))
        self.assertIn(f'The first red run was at {OLD} ([run](https://github.com/o/r/actions/runs/40))', body['body'])
        self.assertIn(f'at {NEW} ([run](https://github.com/o/r/actions/runs/50))', body['body'])
        self.assertEqual(ci_result.SINCE.search(body['body']).groups(), (OLD, '40'))

    def test_an_edited_body_without_the_marker_starts_anew(self):
        github = FakeGitHub(RED, [{'number': 7, 'body': None}])
        ci_result.main_issue(github, 50)
        self.assertEqual(ci_result.SINCE.search(github.writes[0][2]['body']).groups(), (NEW, '50'))

    def test_a_green_run_comments_and_closes(self):
        github = FakeGitHub(GREEN, [{'number': 7, 'body': ''}])
        self.assertEqual(ci_result.main_issue(github, 50), 'closed issue 7')
        self.assertEqual([(method, path) for method, path, _ in github.writes],
                         [('POST', 'issues/7/comments'), ('PATCH', 'issues/7')])
        self.assertEqual(github.writes[1][2]['state'], 'closed')

    def test_a_gate_that_failed_alone_is_red(self):
        github = FakeGitHub([('docs', 'success'), ('CI passed', 'failure'), ('Issue', None)], [{'number': 7, 'body': ''}])
        self.assertEqual(ci_result.main_issue(github, 50), 'updated issue 7')
        self.assertIn('- [CI passed]', github.writes[0][2]['body'])

    def test_a_green_run_without_an_issue_writes_nothing(self):
        github = FakeGitHub(GREEN)
        ci_result.main_issue(github, 50)
        self.assertEqual(github.writes, [])

    def test_a_cancelled_run_or_an_old_commit_writes_nothing(self):
        for jobs in (RED, GREEN):
            for state in ({'conclusion': 'cancelled'}, {'head': OLD}):
                github = FakeGitHub(jobs, [{'number': 7, 'body': ''}], **state)
                ci_result.main_issue(github, 50)
                self.assertEqual(github.writes, [])

    def test_a_run_without_the_gate_is_red(self):
        github = FakeGitHub([('Lint', 'success')], [{'number': 7, 'body': ''}])  # such as a renamed gate
        self.assertEqual(ci_result.main_issue(github, 50), 'updated issue 7')
        self.assertIn('- none is named: see the run', github.writes[0][2]['body'])

    def nightly(self, jobs, *issues, runs=(), results=None, **state):
        """What a nightly run with these jobs writes. `results` are those of NEEDS, else the jobs' own."""
        github = FakeGitHub([*jobs, ('Issue', None)], issues, label='nightly-x', runs=runs, **state)
        results = results or [result for _, result in jobs]
        env = {'NEEDS': json.dumps({str(index): {'result': result} for index, result in enumerate(results)})}
        with mock.patch.dict('os.environ', env), mock.patch('sys.stdout', io.StringIO()):
            self.assertEqual(ci_result.main(
                ['nightly-issue', '50', '--label', 'nightly-x', '--name', 'The nightly X run'], github), 0)
        return github.writes

    def test_the_issue_of_a_nightly_run(self):
        for result in ('failure', 'timed_out', 'cancelled', 'skipped'):  # a skipped job checked nothing
            red = [('images', 'success'), ('Native', result)]
            [(method, path, body)] = self.nightly(red, head=OLD)  # main may have moved on: the night's result stands
            self.assertEqual((method, path, body['title'], body['labels']),
                             ('POST', 'issues', 'The nightly X run fails on main', ['nightly-x']))
            self.assertIn('- [Native](', body['body'])
            self.assertNotIn('[images]', body['body'])
            [(method, path, body)] = self.nightly(red, NIGHTLY_ISSUE)
            self.assertEqual((method, path), ('PATCH', 'issues/7'))
            self.assertIn(f'<!-- red since {OLD} 40 -->', body['body'])
        self.assertEqual(self.nightly(NIGHTLY_GREEN), [])
        self.assertEqual([(method, path) for method, path, _ in self.nightly(NIGHTLY_GREEN, NIGHTLY_ISSUE)],
                         [('POST', 'issues/7/comments'), ('PATCH', 'issues/7')])

    def test_a_job_that_github_has_not_concluded_yet_is_not_green(self):
        [(method, path, body)] = self.nightly([('Native', None)], NIGHTLY_ISSUE, results=['failure'])
        self.assertEqual((method, path), ('PATCH', 'issues/7'))
        self.assertIn('see the run', body['body'])

    def test_an_older_nightly_run_changes_nothing(self):
        def run(number, event='schedule', conclusion='failure'):
            return {'id': number, 'event': event, 'conclusion': conclusion}

        for newer in (run(60), run(60, conclusion='success'), run(60, conclusion=None)):
            self.assertEqual(self.nightly(NIGHTLY_GREEN, NIGHTLY_ISSUE, runs=[newer, run(50)]), [])
        for other in (run(60, conclusion='cancelled'), run(60, event='pull_request'), run(40)):
            self.assertEqual(len(self.nightly(NIGHTLY_GREEN, NIGHTLY_ISSUE, runs=[other, run(50)])), 2)

    def test_a_refusal_is_a_message(self):
        github = mock.Mock()
        github.get.side_effect = Refused('Resource not accessible (HTTP 403)', 403)
        with mock.patch('sys.stdout', io.StringIO()) as out:
            self.assertEqual(ci_result.main(['main-issue', '50'], github), 1)
        self.assertIn('::error::Resource not accessible', out.getvalue())


if __name__ == '__main__':
    unittest.main()
