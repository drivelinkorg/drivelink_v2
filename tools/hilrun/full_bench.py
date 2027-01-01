"""When the next full bench run on main is due (simulation/D-40, simulation/D-92). It needs git alone, no pytest and no board."""
from __future__ import annotations

from dataclasses import dataclass
import datetime
import re
import subprocess

from validation import state

from . import areas

LOG = 'plans/hardware-log.md'
MAIN = 'origin/main'
START = '17f8ccdf6f005f91c680d17ded56762667599941'  # main before the rule: the count starts here until the first full run
STEP = 'Full bench run'
MOST_PRS = 10
MOST_DAYS = 14
_ROW = re.compile(rf'^\| (\d{{4}}-\d\d-\d\d) \| {STEP} \| `([0-9a-f]{{40}})` .*\| pass', re.M)
_NUMBER = re.compile(r'^Merge pull request (#\d+) |\((#\d+)\)$')
_LOG_ROW = re.compile(r'^([+-])\| \d{4}-\d\d-\d\d \|', re.M)


@dataclass(frozen=True)
class Run:
    """A full bench run that passed: its day and the commit of main that it tested."""
    day: datetime.date
    commit: str


@dataclass(frozen=True)
class Status:
    last: Run | None
    skipped: tuple[str, ...]  # the PRs merged since then that changed the firmware without a run, oldest first: `#12`
    today: datetime.date

    @property
    def due(self):
        late = self.last is None or (self.today - self.last.day).days >= MOST_DAYS
        return len(self.skipped) >= MOST_PRS or bool(self.skipped) and late

    @property
    def text(self):
        count = f'{len(self.skipped)} merged PR{"" if len(self.skipped) == 1 else "s"} skipped the bench'
        if self.last is None:
            return f'Full bench run: {"due" if self.due else "not due"}. None has passed yet, and {count}.'
        since = f'{count} since the last one ({self.last.day}, {self.last.commit[:8]})'
        if self.due or not self.skipped:
            return f'Full bench run: {"due" if self.due else "not due"}. {since}.'
        day = self.last.day + datetime.timedelta(days=MOST_DAYS)
        return f'Full bench run: not due. {since}. It is due with {MOST_PRS}, or on {day}.'

    def to_dict(self):
        return dict(due=self.due, skipped=list(self.skipped), text=self.text,
                    last=self.last and dict(date=self.last.day.isoformat(), commit=self.last.commit))


def last_run(log):
    """The newest full bench run in the hardware log, whose newest row comes first."""
    runs = [Run(datetime.date.fromisoformat(day), commit) for day, commit in _ROW.findall(log)]
    return max(runs, key=lambda run: run.day, default=None)


def _git(*args):
    try:
        return state.git('-c', 'core.quotepath=off', *args).decode('utf-8', 'replace')
    except subprocess.CalledProcessError as exc:
        raise RuntimeError(f'git {args[0]} failed: {exc.stderr.decode("utf-8", "replace").strip()}') from exc


def _adds_a_row(sha):
    """Whether a commit of main adds a row to the hardware log. An edited row is taken out and put in again."""
    signs = _LOG_ROW.findall(_git('diff', '-U0', f'{sha}^1', sha, '--', LOG))
    return signs.count('+') > signs.count('-')


def skipped_since(commit, main=MAIN):
    """What reached main after a commit, changed a main or aux image and logged no hardware run, oldest first.

    One entry for each commit of main: the number of its PR however it was merged, or the commit where no PR is named.
    """
    found = []
    commits = _git('log', '--first-parent', '--diff-merges=first-parent', '--no-renames', '--name-only', '--reverse',
                   '--format=%x01%H %s', f'{commit}..{main}')
    for entry in commits.split('\x01')[1:]:
        subject, *paths = entry.strip().split('\n')
        sha, _, title = subject.partition(' ')
        if any(areas.in_an_image(path) for path in paths if path) and not (LOG in paths and _adds_a_row(sha)):
            number = _NUMBER.search(title)
            found.append(number[1] or number[2] if number else sha[:8])
    return tuple(dict.fromkeys(found))


def status(today, main=MAIN):
    last = last_run(_git('show', f'{main}:{LOG}'))
    return Status(last, skipped_since(last.commit if last else START, main), today)


def main_commits(main=MAIN):
    """The commits that main has pointed to, so not those of a branch that it merged."""
    return set(_git('rev-list', '--first-parent', main).split())


def refusals(reports, main_commits):
    """Why these two reports of the runner are no full bench run, or nothing."""
    found = []
    # A run with an aux is one of the pair, not of its main.
    if sorted(report['run']['board_kind'] for report in reports if 'aux' not in report['boards']) != sorted(areas.BUILDS):
        found.append(f'it needs one run of each main: {", ".join(areas.BUILDS)}')
    commits = {report['run']['git']['sha'] for report in reports}
    if len(commits) != 1:
        found.append('the runs tested different commits')
    for report in reports:
        run = report['run']
        if run['groups'] != ['everything'] or any(value for name, value in run['filters'].items() if name != 'long'):
            found.append(f'{run["id"]} is no run of `everything` alone')
        if run['git']['dirty']:
            found.append(f'{run["id"]} ran with uncommitted changes')
        if run['git']['sha'] not in main_commits:
            found.append(f'{run["id"]} tested {run["git"]["sha"][:8]}, which is no commit of {MAIN}')
        left = [f'{case["id"]}@{case["image"]} {case["verdict"]}' for case in report['tests']
                if case['verdict'] not in ('pass', 'pass-after-rerun')]
        if left or not report['tests'] or report['verdict'] not in ('pass', 'pass-after-rerun'):
            found.append(f'{run["id"]} did not pass every case: {", ".join(left) or report["verdict"]}')
    return found


def row(reports, folders):
    """The row for the hardware log. `last_run` reads it again."""
    reports = sorted(reports, key=lambda report: list(areas.BUILDS).index(report['run']['board_kind']))
    runs = ', '.join(f'{report["run"]["target"]} everything {report["run"]["id"]}' for report in reports)
    counts = ', '.join(
        f'{report["run"]["target"]} {len(report["tests"])}'
        + (f' with {again} after a rerun' if (again := sum(bool(case.get('rerun')) for case in report['tests'])) else '')
        for report in reports)
    evidence = ', '.join(f'`{folders[report["run"]["id"]]}/report.json`' for report in reports)
    return (f'| {max(report["run"]["ended"] for report in reports)[:10]} | {STEP} | `{reports[0]["run"]["git"]["sha"]}` of main: '
            f'{runs}. No main and aux pair ran | pass (every case: {counts}). Evidence: {evidence} |')
