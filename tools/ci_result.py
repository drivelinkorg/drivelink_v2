"""The result of a CI run (.github/workflows/ci.yml): the merge gate and the issue for a red main.

    python tools/ci_result.py gate               # the job `CI passed`; reads NEEDS, SELECTED and DRAFT
    python tools/ci_result.py main-issue RUN_ID  # after a run of main
    python tools/ci_result.py nightly-issue RUN_ID --label LABEL --name NAME  # after a nightly run

`gate` fails unless every job that --affected selected succeeded: GitHub counts a
skipped job as passed, also when it was skipped because a job it needs failed. A
draft's cancelled run passes, because it says nothing about a merge.

`main-issue` keeps one open issue with the label `main-broken` while CI fails on
main (ci_gate/D-11). A cancelled run, or one whose commit is no longer the head of
main, changes nothing: a newer run reports.

`nightly-issue` does the same for another workflow under a label of its own: the issue is
open while a job of its latest run failed. It names the jobs, not what they found, because
issues are public. Standard library only.
"""
import argparse
import dataclasses
import json
import os
import re
import sys

from github_rest import PER_PAGE, GitHub, GitHubError

GATE = 'CI passed'  # the job's name in ci.yml
# A job that hits its time limit can end as cancelled. A cancelled run doesn't get this far.
BAD = ('failure', 'timed_out', 'cancelled')
SINCE = re.compile(r'<!-- red since ([0-9a-f]{40}) (\d+) -->')


@dataclasses.dataclass(frozen=True)
class Tracked:
    """An issue that is open while its runs of main fail."""
    label: str
    name: str  # of the runs, as the subject of a sentence


MAIN = Tracked('main-broken', 'CI')


def gate_problems(needs, selected):
    """Why the run did not pass, one line per job. `needs` is GitHub's needs
    context, `selected` the {job: run} of validate.py --affected (None without one)."""
    if needs.get('changes', {}).get('result') != 'success' or selected is None:
        return [f"changes: {needs.get('changes', {}).get('result', 'missing')}, so no job was selected"]
    problems = [f"{job}: {need['result']}" for job, need in needs.items() if need['result'] in ('failure', 'cancelled')]
    named = {line.partition(':')[0] for line in problems}
    problems += [f"{job}: selected, but {needs.get(job, {}).get('result', 'missing')}"
                 for job, on in selected.items()
                 if on and job not in named and needs.get(job, {}).get('result') != 'success']
    return problems


def gate(env):
    needs = json.loads(env['NEEDS'])
    results = {need['result'] for need in needs.values()}
    if env.get('DRAFT') == 'true' and 'cancelled' in results and 'failure' not in results:
        print('::notice::This draft run was cancelled; the newer run reports.')
        return 0
    run = env.get('SELECTED', '').strip()
    selected = json.loads(run)['jobs'] if run else None
    problems = gate_problems(needs, selected)
    for line in problems:
        print(f'::error::{line}')
    if not problems:
        print(f'{sum(selected.values())} selected jobs passed')
    return 1 if problems else 0


def run_jobs(github, run_id):
    """Every job of the run's latest attempt."""
    jobs, page = [], 1
    while True:
        data = github.get(f'actions/runs/{run_id}/jobs', {'per_page': PER_PAGE, 'page': page}).data
        jobs += data['jobs']
        if not data['jobs'] or len(jobs) >= data['total_count']:
            return jobs
        page += 1


def commit_and_run(github, sha, run_id):
    return f'{sha} ([run](https://github.com/{github.repo}/actions/runs/{run_id}))'


def issue_body(github, tracked, sha, run_id, failed, since):
    lines = [f'{tracked.name} fails on `main` at {commit_and_run(github, sha, run_id)}.', '', 'Failed jobs:']
    lines += [f"- [{job['name']}]({job['html_url']})" for job in failed]
    lines += ['', f'The first red run was at {commit_and_run(github, *since)}.', '',
              f'{tracked.name} edits this issue after each run on `main` and closes it when it passes '
              '(`tools/ci_result.py`).', '', f'<!-- red since {since[0]} {since[1]} -->']
    return '\n'.join(lines)


def update_issue(github, tracked, sha, run_id, failed):
    """Open, edit or close the issue after a run with these failed jobs; returns what was done."""
    issue = github.open_issue(tracked.label)
    if not failed:
        if issue is None:
            return 'the run passed and no issue is open'
        number = issue['number']
        github.post(f'issues/{number}/comments',
                    {'body': f'{tracked.name} passes on `main` again at {commit_and_run(github, sha, run_id)}.'})
        github.patch(f'issues/{number}', {'state': 'closed', 'state_reason': 'completed'})
        return f'closed issue {number}'
    if issue is None:
        body = issue_body(github, tracked, sha, run_id, failed, (sha, str(run_id)))
        number = github.post('issues', {'title': f'{tracked.name} fails on main', 'body': body,
                                        'labels': [tracked.label]}).data['number']
        return f'opened issue {number}'
    since = SINCE.search(issue['body'] or '')
    body = issue_body(github, tracked, sha, run_id, failed, since.groups() if since else (sha, str(run_id)))
    github.patch(f"issues/{issue['number']}", {'body': body})
    return f"updated issue {issue['number']}"


def main_issue(github, run_id):
    """The issue for this run of main; returns what was done."""
    run = github.get(f'actions/runs/{run_id}').data
    sha = run['head_sha']
    if run['conclusion'] == 'cancelled':
        return 'the run was cancelled: nothing to do'
    if github.get('commits/main').data['sha'] != sha:
        return 'main has moved on: its newer run reports'
    jobs = run_jobs(github, run_id)
    gate = [job for job in jobs if job['name'] == GATE]
    failed = [job for job in jobs if job['conclusion'] in BAD and job['name'] != GATE]
    passed = not failed and any(job['conclusion'] == 'success' for job in gate)
    # The gate repeats what the others say, unless it failed alone.
    return update_issue(github, MAIN, sha, run_id, [] if passed else failed or gate)


def nightly_issue(github, run_id, tracked):
    """The issue of a nightly workflow after this run, whose last job this is; returns what was done."""
    # This job has no conclusion yet. A skipped one didn't check anything.
    failed = [job for job in run_jobs(github, run_id) if job['conclusion'] not in ('success', None)]
    return update_issue(github, tracked, github.get(f'actions/runs/{run_id}').data['head_sha'], run_id, failed)


def main(argv=None, github=None):
    parser = argparse.ArgumentParser(description='The result of a CI run: the merge gate and the issue for a red main.')
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('gate', help='fail unless every selected job passed (reads NEEDS, SELECTED and DRAFT)')
    issue = commands.add_parser('main-issue', help=f'keep the {MAIN.label} issue after a run of main')
    issue.add_argument('run_id', type=int)
    nightly = commands.add_parser('nightly-issue', help='keep the issue of a nightly workflow after a run of main')
    nightly.add_argument('run_id', type=int)
    nightly.add_argument('--label', required=True, help="the issue's own label")
    nightly.add_argument('--name', required=True, help='what runs, as the subject of a sentence: "The nightly X run"')
    args = parser.parse_args(argv)
    if args.command == 'gate':
        return gate(os.environ)
    try:
        github = github or GitHub()
        print(main_issue(github, args.run_id) if args.command == 'main-issue'
              else nightly_issue(github, args.run_id, Tracked(args.label, args.name)))
    except GitHubError as error:
        print(f'::error::{error}')
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
