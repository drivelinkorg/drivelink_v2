#!/usr/bin/env python3
"""Read, open and edit pull requests over GitHub's REST API, on a PC and in a cloud session.

    python tools/pr.py find [BRANCH] [--state all]        # the PRs of a branch
    python tools/pr.py view [N]                           # state, branches, commits, files, description
    python tools/pr.py body [N]                           # the description alone, to edit it
    python tools/pr.py diff [N]
    python tools/pr.py checks [N]                         # CI of its last commit
    python tools/pr.py log JOB [--lines 80]               # the end of a job's log; checks names the failed jobs
    python tools/pr.py create --title T --body-file F [--draft] [--base main]
    python tools/pr.py edit [N] [--title T] [--body-file F] [--base B] [--add-label L]
    python tools/pr.py ready [N]                          # mark a draft ready for review

N defaults to the open PR of the current branch, and BRANCH to that branch. A
body file of `-` is standard input. Cloud sessions refuse `gh pr`, which uses
GraphQL (ci_gate/D-28). There is no command to merge: the user does that.

Exit codes: 0 done, 1 refused or failed. Standard library only; needs gh.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys

import github_rest

ROOT = Path(__file__).resolve().parents[1]
ESCAPES = re.compile(r'\x1b\[[0-9;?]*[A-Za-z]')
TIMESTAMP = re.compile(r'^\ufeff?\d{4}-\d\d-\d\dT[\d:.]+Z ?', re.MULTILINE)
# ci.yml's last job says whether the PR may merge, under one of these names (docs/development.md).
NO_CI = 'No CI for this label'
RESULTS = ('CI passed', 'Draft checks', 'Checks passed, base is not main', NO_CI)
FAILED = ('failure', 'timed_out', 'action_required', 'startup_failure')


class PrError(Exception):
    """A clean error message for the user."""


def state(pull):
    """merged, closed, draft or ready, of a PR as REST returns it."""
    if pull.get('merged_at'):
        return 'merged'
    if pull['state'] == 'closed':
        return 'closed'
    return 'draft' if pull.get('draft') else 'ready'


def of_branch(github, branch, which='open'):
    """The PRs whose head is this branch of the repository."""
    owner = github.repo.split('/')[0]
    return list(github.pages('pulls', {'head': f'{owner}:{branch}', 'state': which}))


def current_branch():
    done = subprocess.run(['git', 'branch', '--show-current'], cwd=ROOT, capture_output=True, text=True)
    branch = done.stdout.strip()
    if not branch:
        raise PrError('no current branch: name the PR or the branch')
    return branch


def number_of(github, number):
    if number:
        return number
    branch = current_branch()
    pulls = of_branch(github, branch)
    if len(pulls) != 1:
        raise PrError(f'{branch} has {len(pulls) or "no"} open PR{"s" if pulls else ""}: name the PR')
    return pulls[0]['number']


def line(pull):
    return f'#{pull["number"]} {state(pull)}  {pull["title"]}  {pull["html_url"]}'


def body_of(path):
    try:
        return sys.stdin.read() if path == '-' else Path(path).read_text(encoding='utf-8')
    except UnicodeDecodeError:
        raise PrError(f'{path} is not UTF-8') from None


def find(github, args):
    branch = args.branch or current_branch()
    pulls = of_branch(github, branch, args.state)
    for pull in pulls:
        print(line(pull))
    if not pulls:
        print(f'no {"" if args.state == "all" else args.state + " "}PR from {branch}')


def view(github, args):
    pull = github.get(f'pulls/{args.number}').data
    print(line(pull))
    print(f'{pull["head"]["ref"]} ({pull["head"]["sha"][:12]}) into {pull["base"]["ref"]}')
    labels = ', '.join(label['name'] for label in pull.get('labels') or [])
    if labels:
        print(f'labels: {labels}')
    print('\nCommits:')
    for commit in github.pages(f'pulls/{args.number}/commits'):
        print(f'  {commit["sha"][:12]} {commit["commit"]["message"].splitlines()[0]}')
    print('\nFiles:')
    for file in github.pages(f'pulls/{args.number}/files'):
        print(f'  {file["status"]:<8} +{file["additions"]} -{file["deletions"]}  {file["filename"]}')
    print(f'\n{pull.get("body") or "(no description)"}')


def body(github, args):
    # As it is, so that an edited copy differs only in the edit; GitHub's own editor saves CRLF.
    print((github.get(f'pulls/{args.number}').data.get('body') or '').replace('\r\n', '\n'), end='')


def diff(github, args):
    print(github.get(f'pulls/{args.number}', accept='application/vnd.github.diff').data or '', end='')


def listed(github, path, key, **params):
    """Every item of a list that GitHub returns under a key, beside its total."""
    page, items = 1, []
    while True:
        data = github.get(path, {**params, 'per_page': github_rest.PER_PAGE, 'page': page}).data
        items += data[key]
        if not data[key] or len(items) >= data['total_count']:
            return items
        page += 1


def check_runs(github, sha):
    """The commit's check runs, each with the name of its workflow: None if it has none."""
    runs = listed(github, f'commits/{sha}/check-runs', 'check_runs')
    workflows = {run['check_suite_id']: run['name']
                 for run in listed(github, 'actions/runs', 'workflow_runs', head_sha=sha)}
    return [{**run, 'workflow': workflows.get((run.get('check_suite') or {}).get('id'))} for run in runs]


def job_name(run):
    return f'{run["name"]} ({run["workflow"]})' if run['workflow'] else run['name']


def latest(runs):
    """One run per job of a workflow: the newest, as a draft's run and the ready run share a commit.
    Two workflows can each have a job of the same name.
    The result jobs count as one job. A label that starts no CI skips every job and adds a
    result, and marking a PR ready cancels the draft's jobs, so those runs count only when
    there is no other."""
    def order(run):
        return run['conclusion'] not in ('skipped', 'cancelled') and run['name'] != NO_CI, run['id']
    newest = {}
    for run in sorted(runs, key=order):
        newest[run['workflow'], 'result' if run['name'] in RESULTS else run['name']] = run
    return list(newest.values())


def checks(github, args):
    sha = github.get(f'pulls/{args.number}').data['head']['sha']
    runs = latest(check_runs(github, sha))
    failed = [run for run in runs if run['conclusion'] in FAILED]
    going = [run for run in runs if run['status'] != 'completed']
    count = {name: sum(run['conclusion'] == name for run in runs) for name in ('success', 'skipped', 'cancelled')}
    print(f'{sha[:12]}: {len(failed)} failed, {len(going)} running or queued, {count["success"]} passed, '
          f'{count["skipped"]} skipped, {count["cancelled"]} cancelled')
    for run in runs:
        if run['name'] in RESULTS:
            print(f'  {run["name"]}: {run["conclusion"] or run["status"]}')
    for run in failed:
        print(f'  failed   {job_name(run)}  {run["html_url"]}')
        print(f'           python tools/pr.py log {run["id"]}')
    for run in going:
        print(f'  {run["status"]:<8} {job_name(run)}')


def log(github, args):
    path = f'repos/{github.repo}/actions/jobs/{args.job}/logs'
    code, text, error = github.run(['api', path])
    if code and '--allow-escape-sequences' in error:  # newer gh; older ones don't know the flag
        code, text, error = github.run(['api', '--allow-escape-sequences', path])
    if code:
        raise PrError(f'no log of job {args.job}: {error.strip()}')
    lines = ESCAPES.sub('', TIMESTAMP.sub('', text.replace('\r\n', '\n'))).splitlines()
    print('\n'.join(lines[-args.lines:]))


def create(github, args):
    pull = github.post('pulls', {'title': args.title, 'body': body_of(args.body_file), 'base': args.base,
                                 'head': args.head or current_branch(), 'draft': args.draft}).data
    print(line(pull))


def edit(github, args):
    changes = {'title': args.title, 'base': args.base,
               'body': body_of(args.body_file) if args.body_file else None}
    changes = {name: value for name, value in changes.items() if value is not None}
    if not changes and not args.add_label:
        raise PrError('nothing to change: give --title, --body-file, --base or --add-label')
    if changes:
        github.patch(f'pulls/{args.number}', changes)
    if args.add_label:
        github.post(f'issues/{args.number}/labels', {'labels': args.add_label})
    print(line(github.get(f'pulls/{args.number}').data))


def ready(github, args):
    """REST can't do this. A cloud session's proxy has a route of its own; its refusal of
    GraphQL names it. Elsewhere `gh pr ready` works."""
    pull = github.get(f'pulls/{args.number}').data
    if state(pull) == 'draft':
        try:
            if os.environ.get('CLAUDE_CODE_REMOTE') == 'true':
                github.post(f'pulls/{args.number}/ccr/ready_for_review', {})
            else:
                code, _, error = github.run(['pr', 'ready', str(args.number), '--repo', github.repo])
                if code:
                    raise PrError(error.strip())
            pull = github.get(f'pulls/{args.number}').data
        except (github_rest.GitHubError, PrError) as error:
            raise PrError(f'{error}\nAsk the user to press "Ready for review" on {pull["html_url"]}') from None
    print(line(pull))
    if state(pull) == 'draft':
        raise PrError(f'still a draft: ask the user to press "Ready for review" on {pull["html_url"]}')


def arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    command = commands.add_parser('find')
    command.add_argument('branch', nargs='?')
    command.add_argument('--state', choices=['open', 'closed', 'all'], default='open')
    command.set_defaults(handler=find)
    command = commands.add_parser('log')
    command.add_argument('job', type=int)
    command.add_argument('--lines', type=int, default=80)
    command.set_defaults(handler=log)
    command = commands.add_parser('create')
    command.add_argument('--title', required=True)
    command.add_argument('--body-file', required=True)
    command.add_argument('--base', default='main')
    command.add_argument('--head', help='the pushed branch (default: the current one)')
    command.add_argument('--draft', action='store_true')
    command.set_defaults(handler=create)
    for handler in (view, body, diff, checks, edit, ready):
        command = commands.add_parser(handler.__name__)
        command.add_argument('number', nargs='?', type=int)
        command.set_defaults(handler=handler)
        if handler is edit:
            command.add_argument('--title')
            command.add_argument('--body-file')
            command.add_argument('--base')
            command.add_argument('--add-label', action='append')
    return parser.parse_args(argv)


def main(argv=None, github=None):
    args = arguments(argv)
    github = github or github_rest.GitHub()
    try:
        if 'number' in args:
            args.number = number_of(github, args.number)
        args.handler(github, args)
    except (PrError, github_rest.GitHubError, OSError) as error:
        print(f'pr: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        stream.reconfigure(encoding='utf-8', errors='replace')
    sys.exit(main())
