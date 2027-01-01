"""What the kept runs say about each case: counts, the last result, the last pass and the usual time.

The run folders sit beside a board's lock. Reports of schema 1 (before hw_tests T6) and 2 both count, by node ID
and image. A folder without a readable report of the runner is left out, such as those of `aux_hil_bench.py`.
"""
from __future__ import annotations

from dataclasses import dataclass, field
import statistics

from bench import read_json
from bench.boards import DEFAULT_KIND, PAIRS

SCHEMAS = (1, 2)
PASSED = ('pass', 'pass-after-rerun')
FAILED = ('fail', 'error')
TYPICAL_PASSES = 10  # the usual time is the median of this many passes, the newest ones


@dataclass(frozen=True)
class Result:
    """How a case ended in one run."""
    verdict: str
    rerun: bool
    seconds: float | None  # of the last attempt, without the time that a person took
    run: str
    started: str
    sha: str
    dirty: bool

    @property
    def passed(self):
        return self.verdict in PASSED

    @property
    def failed(self):
        return self.verdict in FAILED


@dataclass
class Case:
    """The results of one case on one image, the oldest first."""
    results: list[Result] = field(default_factory=list)

    @property
    def counts(self):
        return dict(runs=len(self.results), failed=sum(result.failed for result in self.results),
                    reruns=sum(result.rerun for result in self.results))

    @property
    def last(self):
        """The last pass or failure. A case that deferred itself says nothing about the one before."""
        return next((result for result in reversed(self.results) if result.passed or result.failed), None)

    @property
    def last_pass(self):
        return next((result for result in reversed(self.results) if result.passed), None)

    @property
    def typical_s(self):
        times = [result.seconds for result in self.results if result.passed and result.seconds is not None]
        return statistics.median(times[-TYPICAL_PASSES:]) if times else None


def target_of(run):
    """The target of a run, from the `run` table of its report. A pair's has the kind of its main as `board_kind`."""
    return run['target'] if run.get('target') in PAIRS else run.get('board_kind', DEFAULT_KIND)


def _results(path, target):
    """The rows of a report that count, as pairs of (node, image) and Result. Raises on a report of another form."""
    report = read_json(path)
    run = report['run']
    if report['schema'] not in SCHEMAS or target_of(run) != target:
        return []
    git = run['git']
    rows = []
    for row in report['tests']:
        if not row['attempts'] or row['verdict'] == 'stopped':
            continue  # never started, or cut off by a stop: neither a run nor a failure
        rows.append(((row['id'], row['image']),
                     Result(row['verdict'], bool(row.get('rerun')), row['attempts'][-1].get('duration_s'), run['id'],
                            run['started'], git['sha'], bool(git.get('dirty')))))
    return rows


def load(root, target):
    """{(node, image): Case} over the run folders in `root`."""
    cases = {}
    for path in sorted(root.glob('*/report.json')):
        try:
            rows = _results(path, target)
        except (OSError, ValueError, KeyError, TypeError, AttributeError, IndexError):
            continue
        for key, result in rows:
            cases.setdefault(key, Case()).results.append(result)
    return cases


def add_counts(report, root, target):
    """Give each case that failed or was rerun its counts over the kept runs, this one included."""
    unstable = [row for row in report['tests'] if row['attempts'] and (row['rerun'] or row['verdict'] in FAILED)]
    cases = load(root, target) if unstable else {}
    for row in unstable:
        if (row['id'], row['image']) in cases:
            row['history'] = cases[row['id'], row['image']].counts


def counts_line(node, image, counts):
    return f"{node}@{image}: {counts['runs']} runs, {counts['failed']} failed, {counts['reruns']} reruns"
