"""tools/github_rest.py: requests, paging and the kinds of failure, with a fake gh."""
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import github_rest
from github_rest import GitHub, RateLimited, Refused, Unavailable


def answer(status=200, data=None, headers=None):
    lines = [f'HTTP/2.0 {status} Any', *(f'{name}: {value}' for name, value in (headers or {}).items())]
    return 0 if status < 400 else 1, '\r\n'.join(lines) + '\r\n\r\n' + json.dumps(data), ''


class Gh:
    def __init__(self, *answers):
        self.answers = list(answers)
        self.calls = []

    def __call__(self, args, text=None):
        self.calls.append((args, text))
        return self.answers.pop(0)


class RequestTest(unittest.TestCase):
    def fails(self, kind, *result):
        with self.assertRaises(kind) as caught:
            GitHub(run=Gh(*result), clock=lambda: 1000).get('issues')
        return caught.exception

    def test_a_path_is_in_the_repository_unless_it_starts_with_a_slash(self):
        gh = Gh(answer(data={'number': 1}), answer(data={}), answer(data={}))
        github = GitHub('o/r', gh)
        self.assertEqual(github.get('issues/1', {'q': 'a b&c'}).data, {'number': 1})
        github.get('/search/issues')
        github.get('')
        self.assertEqual([args[-1] for args, _ in gh.calls],
                         ['repos/o/r/issues/1?q=a+b%26c', 'search/issues', 'repos/o/r'])

    def test_a_body_goes_to_stdin_as_json(self):
        gh = Gh(answer(201, {'id': 5}), answer())
        github = GitHub('o/r', gh)
        github.post('issues', {'title': 'Ünit "x"'})
        github.patch('issues/5', {'state': 'closed'})
        args, text = gh.calls[0]
        self.assertEqual(args, ['api', '--include', '--method', 'POST', 'repos/o/r/issues', '--input', '-'])
        self.assertEqual(json.loads(text), {'title': 'Ünit "x"'})
        self.assertEqual(gh.calls[1][0][3], 'PATCH')

    def test_another_format_is_text(self):
        gh = Gh((0, 'HTTP/2.0 200 OK\r\n\r\ndiff --git a/x b/x\n\n+1\n', ''))
        self.assertEqual(GitHub('o/r', gh).get('pulls/1', accept='application/vnd.github.diff').data,
                         'diff --git a/x b/x\n\n+1\n')
        self.assertEqual(gh.calls[0][0][-2:], ['--header', 'Accept: application/vnd.github.diff'])

    def test_no_answer_is_unavailable(self):
        self.assertIn('refused it', str(self.fails(Unavailable, (1, '', 'connection refused it'))))
        self.assertIn('gh auth login', str(self.fails(Unavailable, (4, '', 'to get started'))))
        self.fails(Unavailable, answer(502, {'message': 'Bad gateway'}))
        self.fails(Unavailable, answer(401, {'message': 'Bad credentials'}))

    def test_only_a_write_without_an_answer_may_have_arrived(self):
        for method, maybe_sent in (('GET', False), ('POST', True), ('PATCH', True)):
            for result in ((1, '', 'offline'), answer(502, {})):
                with self.assertRaises(Unavailable) as caught:
                    GitHub(run=Gh(result)).request(method, 'issues')
                self.assertEqual(caught.exception.maybe_sent, maybe_sent)

    def test_a_refusal_keeps_the_status_and_the_fields(self):
        error = self.fails(Refused, answer(422, {'message': 'Validation Failed', 'errors': [
            {'resource': 'Label', 'field': 'name', 'code': 'already_exists'}, 'plain']}))
        self.assertEqual(error.status, 422)
        self.assertIn('Label name already_exists; plain', str(error))
        self.assertEqual(self.fails(Refused, answer(403, {'message': 'Must have admin rights'})).status, 403)
        self.assertEqual(self.fails(Refused, (1, 'HTTP/1.1 404 Not Found\n\n<html>', '')).status, 404)

    def test_rate_limits_say_how_long_to_wait(self):
        primary = {'X-RateLimit-Remaining': '0', 'X-RateLimit-Reset': '1042'}
        self.assertEqual(self.fails(RateLimited, answer(403, {'message': 'API rate limit'}, primary)).wait, 42)
        self.assertEqual(self.fails(RateLimited, answer(403, {'message': 'x'}, {'Retry-After': '7'})).wait, 7)
        self.assertEqual(self.fails(RateLimited, answer(
            403, {'message': 'You have exceeded a secondary rate limit'})).wait, 60)
        self.fails(RateLimited, answer(429, {'message': 'Too many'}))

    def test_pages_follow_the_next_link_by_its_query(self):
        link = '<https://api.github.com/repositories/9/issues?per_page=100&after=abc%3D>; rel="next", <x>; rel="last"'
        gh = Gh(answer(data=[1, 2], headers={'Link': link}), answer(data=[3]))
        self.assertEqual(list(GitHub('o/r', gh).pages('issues', {'state': 'all'})), [1, 2, 3])
        self.assertEqual([args[-1] for args, _ in gh.calls],
                         ['repos/o/r/issues?per_page=100&state=all', 'repos/o/r/issues?per_page=100&after=abc%3D'])

    def test_the_open_issue_of_a_label_is_the_oldest_and_no_pull_request(self):
        gh = Gh(answer(data=[{'number': 9}, {'number': 7}, {'number': 3, 'pull_request': {}}]), answer(data=[]))
        github = GitHub('o/r', gh)
        self.assertEqual(github.open_issue('x')['number'], 7)
        self.assertIn('labels=x&state=open', gh.calls[0][0][-1])
        self.assertIsNone(github.open_issue('x'))

    def test_gh_runs_without_its_debug_variables(self):
        # With them stderr holds the request's body, which may be a security report.
        done = subprocess.CompletedProcess([], 0, b'', b'')
        with mock.patch.dict(github_rest.os.environ, {'GH_DEBUG': 'api', 'DEBUG': '1', 'KEPT': 'x'}), \
                mock.patch.object(github_rest.subprocess, 'run', return_value=done) as run:
            github_rest.gh(['api'])
        env = run.call_args.kwargs['env']
        self.assertEqual(('GH_DEBUG' in env, 'DEBUG' in env, env['KEPT']), (False, False, 'x'))

    def test_gh_missing_or_hanging_is_unavailable(self):
        for error in (FileNotFoundError(), subprocess.TimeoutExpired('gh', 1)):
            with mock.patch.object(github_rest.subprocess, 'run', side_effect=error), \
                    self.assertRaises(Unavailable):
                github_rest.gh(['api'])


if __name__ == '__main__':
    unittest.main()
