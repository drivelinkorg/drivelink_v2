"""GitHub's REST API through `gh api`, for the tools under tools/.

    github = GitHub()
    github.get('issues/397').data
    github.post('issues/397/comments', {'body': 'text'})
    for issue in github.pages('issues', {'state': 'all'}): ...

A path is relative to the repository (`repos/<owner>/<name>/`) unless it starts
with `/`. Only REST: cloud sessions refuse the `gh` commands that use GraphQL
(`gh pr`, `gh issue`), while `gh api` works there. Standard library only.

A call that fails raises one of the GitHubError classes, so a caller can tell
"try later" (Unavailable, RateLimited) from "GitHub said no" (Refused). After
Unavailable with `maybe_sent` a write may still have arrived: look for it before
repeating it, but not at once. GitHub's lists show a write some seconds late
(about 3 s when measured on 2026-12-24).
"""
import dataclasses
import json
import os
from pathlib import Path
import re
import subprocess
import time
import urllib.parse

ROOT = Path(__file__).resolve().parents[1]
REPO = 'drivelinkorg/drivelink_v2'
TIMEOUT = 60  # seconds for one request
GH_NEEDS_LOGIN = 4  # gh's exit code without a login
PER_PAGE = 100
STATUS_LINE = re.compile(r'HTTP/[\d.]+ (\d{3})')
NEXT_PAGE = re.compile(r'<([^>]*)>;\s*rel="next"')


def quote(text):
    """A name as one segment of a path."""
    return urllib.parse.quote(text, safe='')


class GitHubError(Exception):
    """A request that did not succeed."""


class Unavailable(GitHubError):
    """No usable answer: offline, no login, no gh, or a server error."""

    maybe_sent = False  # the request was a write, and it may have arrived


class RateLimited(GitHubError):
    """GitHub asks to wait; the request was not carried out."""

    def __init__(self, message, wait):
        super().__init__(message)
        self.wait = wait  # seconds


class Refused(GitHubError):
    """GitHub answered and said no (missing, not allowed, invalid)."""

    def __init__(self, message, status):
        super().__init__(message)
        self.status = status


@dataclasses.dataclass(frozen=True)
class Response:
    status: int
    headers: dict  # lowercase names
    data: object


def gh(args, text=None):
    """Run gh; (exit code, stdout, stderr). Raises Unavailable when it can't run or hangs.

    Without gh's debug variables: with them stderr holds the request's body.
    """
    env = {name: value for name, value in os.environ.items() if name.upper() not in ('GH_DEBUG', 'DEBUG')}
    try:
        done = subprocess.run(['gh', *args], input=None if text is None else text.encode('utf-8'),
                              stdin=subprocess.DEVNULL if text is None else None,
                              capture_output=True, cwd=ROOT, env=env, timeout=TIMEOUT)
    except FileNotFoundError:
        raise Unavailable('gh is not installed (https://cli.github.com)') from None
    except subprocess.TimeoutExpired:
        raise Unavailable(f'GitHub did not answer within {TIMEOUT} s') from None
    return done.returncode, done.stdout.decode('utf-8', 'replace'), done.stderr.decode('utf-8', 'replace')


def parse(output):
    """The Response in the output of `gh api --include`, or None when there is no HTTP answer."""
    output = output.replace('\r\n', '\n')
    status = STATUS_LINE.match(output)
    if not status:
        return None
    head, _, body = output.partition('\n\n')
    headers = {}
    for line in head.split('\n')[1:]:
        name, separator, value = line.partition(':')
        if separator:
            headers[name.strip().lower()] = value.strip()
    try:
        data = json.loads(body) if body.strip() else None
    except ValueError:
        data = body
    return Response(int(status[1]), headers, data)


def message_of(response):
    """GitHub's own words for a failure, with the fields it names."""
    data = response.data if isinstance(response.data, dict) else {}
    text = str(data.get('message') or f'HTTP {response.status}')
    details = []
    for error in data.get('errors') or []:
        if isinstance(error, dict):
            details.append(str(error.get('message') or ' '.join(
                str(error[key]) for key in ('resource', 'field', 'code') if error.get(key))))
        else:
            details.append(str(error))
    return f'{text} ({"; ".join(details)})' if details else text


def wait_seconds(headers, now):
    """How long a rate-limit answer asks to wait (at least a minute when it gives no time)."""
    if headers.get('retry-after', '').isdigit():
        return int(headers['retry-after'])
    if headers.get('x-ratelimit-remaining') == '0' and headers.get('x-ratelimit-reset', '').isdigit():
        return max(1, int(headers['x-ratelimit-reset']) - int(now))
    return 60


def check(response, now):
    """Raise the GitHubError a response stands for, if it is one."""
    if response.status < 400:
        return
    message = message_of(response)
    limited = (response.headers.get('x-ratelimit-remaining') == '0' or 'retry-after' in response.headers
               or 'rate limit' in message.lower())
    if response.status == 429 or (response.status == 403 and limited):
        raise RateLimited(message, wait_seconds(response.headers, now))
    if response.status == 401 or response.status >= 500:
        raise Unavailable(f'{message} (HTTP {response.status})')
    raise Refused(f'{message} (HTTP {response.status})', response.status)


class GitHub:
    def __init__(self, repo=REPO, run=gh, clock=time.time):
        self.repo = repo
        self.run = run
        self.clock = clock

    def request(self, method, path, params=None, body=None, accept=None):
        path = path[1:] if path.startswith('/') else f'repos/{self.repo}/{path}'.rstrip('/')
        if params:
            path += '?' + urllib.parse.urlencode(params)
        args = ['api', '--include', '--method', method, path]
        if accept:  # another format than JSON; the data is then text
            args += ['--header', f'Accept: {accept}']
        text = None
        if body is not None:
            args += ['--input', '-']
            text = json.dumps(body)
        try:
            code, output, error = self.run(args, text)
            response = parse(output)
            if response is None:
                if code == GH_NEEDS_LOGIN:
                    raise Unavailable('gh has no login; run: gh auth login')
                raise Unavailable(error.strip() or f'gh ended with exit code {code} and no answer')
            check(response, self.clock())
        except Unavailable as failure:
            failure.maybe_sent = method != 'GET'
            raise
        return response

    def get(self, path, params=None, accept=None):
        return self.request('GET', path, params, accept=accept)

    def post(self, path, body):
        return self.request('POST', path, body=body)

    def patch(self, path, body):
        return self.request('PATCH', path, body=body)

    def pages(self, path, params=None):
        """Every item of a list, read page by page as they are needed."""
        params = {'per_page': PER_PAGE, **(params or {})}
        while params:
            response = self.get(path, params)
            yield from response.data or []
            link = NEXT_PAGE.search(response.headers.get('link', ''))
            # Only the query of the next link: its path names the repository by number, which
            # a proxy that allows this repository by name may refuse.
            params = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(link[1]).query)) if link else None

    def open_issue(self, label):
        """The open issue a workflow keeps under its own label, or None. The oldest, should there ever be two."""
        return min((issue for issue in self.pages('issues', {'labels': label, 'state': 'open'})
                    if 'pull_request' not in issue), key=lambda issue: issue['number'], default=None)
