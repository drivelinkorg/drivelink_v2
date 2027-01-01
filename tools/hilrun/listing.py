"""What exists and when it last ran, for `hil.py list` and `status` (hw_tests/D-73). No board, lock or CLI."""
from __future__ import annotations

import subprocess
import tomllib

from bench.auxes import aux_adapter
from bench.boards import PAIRS, adapter, main_kind, target_name
from bench.groups import EVERYTHING, GROUPS
from validation import config

from .history import Case
from .selection import FULL_ONLY_REASON, GENERIC, by_groups, case_id, images_of, is_wired

VERSION = 2  # of the JSON
HIL = config.ROOT / 'host' / 'test' / 'hil'
OTHER_CHECKS = HIL / 'other_checks.toml'
EVERYTHING_TEXT = 'Every group with its full-only cases, and the cases marked generic on that image too'
NEVER = Case()


class Commits:
    """How many commits HEAD is ahead of an earlier one, asked of Git once for each."""

    def __init__(self):
        self.known = {}

    def behind(self, sha):
        """None for a commit that this checkout doesn't have."""
        if sha not in self.known:
            found = subprocess.run(['git', 'rev-list', '--count', f'{sha}..HEAD', '--'], cwd=config.ROOT,
                                   capture_output=True, text=True, timeout=30)
            self.known[sha] = int(found.stdout) if found.returncode == 0 else None
        return self.known[sha]


def expected(target, pairs, kept):
    """(seconds, number of cases without a known time) for a run of these pairs of case and image.

    The seconds hold the usual time of each case that has one, and what the runner adds for it and its image.
    """
    board = adapter(main_kind(target))
    times = {(case['nodeid'], image): kept.get((case['nodeid'], image), NEVER).typical_s for case, image in pairs}
    known = {key: seconds for key, seconds in times.items() if seconds is not None}
    total = (sum(known.values()) + len(known) * board.case_overhead_s
             + len({image for _, image in known}) * board.image_overhead_s)
    if known and target in PAIRS:
        total += aux_adapter(PAIRS[target].aux).image_overhead_s
    return round(total), len(times) - len(known)


def _result(result, commits):
    return result and dict(verdict=result.verdict, run=result.run, date=result.started[:10], commit=result.sha,
                           dirty=result.dirty, behind=commits.behind(result.sha))


def case_entry(target, case, image, kept, commits):
    found = kept.get((case['nodeid'], image), NEVER)
    return dict(id=case_id(target, case['nodeid'], image), node=case['nodeid'], image=image, group=case['group'],
                wired=is_wired(case), attended=case['attended'], full_only=case['full_only'],
                generic=GENERIC in images_of(case, target), checklist=list(case['checklist']),
                file=(HIL / case['nodeid'].partition('::')[0]).relative_to(config.ROOT).as_posix(), line=case['line'],
                typical_s=found.typical_s, last=_result(found.last, commits), last_pass=_result(found.last_pass, commits))


def group_entry(target, name, pairs, kept, commits):
    """A group passed when the last of its cases did: the oldest last pass among them (hw_tests/D-73).

    A run of a group leaves its full-only cases out, so its entry counts them apart in `full_only`. They
    count as cases of `everything` (hw_tests/D-81).
    """
    left_out = [] if name == EVERYTHING else [pair for pair in pairs if pair[0]['full_only']]
    pairs = [pair for pair in pairs if pair not in left_out]
    cases = [kept.get((case['nodeid'], image), NEVER) for case, image in pairs]
    passes = [case.last_pass for case in cases if case.last_pass is not None]
    seconds, untimed = expected(target, pairs, kept)
    return dict(name=name, holds=GROUPS.get(name, EVERYTHING_TEXT), cases=len(pairs),
                full_only=len(left_out),
                wired=sum(is_wired(case) for case, _ in pairs), attended=sum(case['attended'] for case, _ in pairs),
                expected_s=seconds, untimed=untimed,
                last_pass=_result(min(passes, key=lambda result: result.started, default=None), commits),
                never_passed=len(cases) - len(passes),
                failed_last=sum(case.last is not None and case.last.failed for case in cases))


def target_entry(target, cases, kept, commits, pairs=None):
    """A main or a pair with its groups and cases: those of `pairs`, or without them all that it has."""
    if pairs is None:
        groups = [(name, by_groups(target, [name]).pick(cases)) for name in (*GROUPS, EVERYTHING)]
        pairs = groups[-1][1]
    else:
        groups = [(name, [pair for pair in pairs if pair[0]['group'] == name]) for name in GROUPS]
    board = adapter(main_kind(target))
    return dict(target=target_name(target), kind=board.kind, title=PAIRS[target].title if target in PAIRS else board.title,
                groups=[group_entry(target, name, found, kept, commits) for name, found in groups if found],
                cases=[case_entry(target, case, image, kept, commits) for case, image in pairs])


def other_checks():
    return tomllib.loads(OTHER_CHECKS.read_text(encoding='utf-8'))['check']


def duration(seconds):
    return f'{round(seconds)} s' if seconds < 90 else f'{round(seconds / 60)} min'


def age(result):
    """The date and commit of a result, and how far back that is."""
    if result['behind'] is None:
        back = ', not in this checkout'
    else:
        back = f", {result['behind']} commits back" if result['behind'] else ''
    return f"{result['date']} at {result['commit'][:8]}{'+' if result['dirty'] else ''}{back}"


def passed_text(group):
    if not group['cases']:
        return FULL_ONLY_REASON
    if group['never_passed'] == group['cases']:
        text = 'never'
    else:
        text = age(group['last_pass']) + (f"; {group['never_passed']} never" if group['never_passed'] else '')
    return text + (f"; {group['failed_last']} failed last" if group['failed_last'] else '')


def time_text(group):
    if not group['cases']:
        return '-'
    if group['untimed'] == group['cases']:
        return 'unknown'
    return duration(group['expected_s']) + (f" + {group['untimed']} untimed" if group['untimed'] else '')


def table(rows):
    widths = [max(map(len, column)) for column in zip(*rows, strict=True)]
    return ['  ' + '  '.join(cell.ljust(width) for cell, width in zip(row, widths, strict=True)).rstrip() for row in rows]


def group_lines(entry):
    rows = [('group', 'cases', 'full only', 'wired', 'attended', 'time', 'last passed')]
    rows += [(group['name'], str(group['cases']), str(group['full_only'] or '-'), str(group['wired'] or '-'), str(group['attended'] or '-'),
              time_text(group), passed_text(group)) for group in entry['groups']]
    return [f"{entry['target']} ({entry['title']})", *table(rows)]


def case_lines(entry):
    """One line for each case. The first column is an ID for `--ids`."""
    rows = []
    for case in entry['cases']:
        tags = [name.replace('_', '-') for name in ('wired', 'attended', 'full_only', 'generic') if case[name]]
        last = f"{case['last']['verdict']} {age(case['last'])}" if case['last'] else 'never ran'
        rows.append((case['id'], ' '.join([case['group'], *tags]),
                     '-' if case['typical_s'] is None else duration(case['typical_s']), last))
    return table(rows) if rows else []


def other_lines(checks):
    return ['Outside this runner', *(line for check in checks for line in (
        f"  {check['name']}" + (f" (moves here in {check['moves']})" if 'moves' in check else ''),
        f"    {check['command']}", f"    needs: {check['needs']}"))]
