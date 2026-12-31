"""Pure decoder for the WeAct H723 loader and app LED (PE3) as sampled by the fixture (M9c).

`FixtureClient.led_trace()` returns `(fixture uptime_us, level)` samples at about 200 Hz.
`decode()` turns them into a list of `LedSegment`s, each a run of one pattern with the fixture time
it started and ended, so a recovery case can say "the install pattern started 1.84 s after the NRST
pulse" or "the loader holds with 7 blinks". The patterns are `stm32_boot::ledStateAt()`:

| Pattern | On | Off |
|---|---|---|
| `heartbeat` (healthy app) | 120 ms | 880 ms |
| `install` (loader installing) | 400 ms | 100 ms |
| `rollback` (loader rolling back) | 100 ms | 400 ms |
| `dfu_arming` (DFU request, double-NRST window) | 50 ms | 50 ms |
| `blinks` (N-blink code) | N x (150 ms on, 150 ms off) | then 1100 ms more off |

`decode_groups()` reads the reports of the self-test image, `ledGroupStateAt()`: groups of blinks with
1100 ms more off after each, and 2200 ms more after the last. A blink code's decoder can't: it drops
the last group and merges equal neighbours.

A steady level for long enough is `off` or `on`. Anything else, including a burst cut by the start
or end of the trace, is left out, so a missed poll or a pattern change costs a pulse, not a wrong
answer. Nothing here talks to hardware.
"""
from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, Sequence

HEARTBEAT = 'heartbeat'
INSTALL = 'install'
ROLLBACK = 'rollback'
DFU_ARMING = 'dfu_arming'
BLINKS = 'blinks'
OFF = 'off'
ON = 'on'

BLINK_ON_MS = 150
BLINK_OFF_MS = 150
BLINK_PAUSE_MS = 1100
STEADY_OFF_MS = 1500  # longer than any pattern's off time (a blink code's 1250 ms)
STEADY_ON_MS = 1000  # longer than any pattern's on time (install's 400 ms)
GLITCH_MS = 15  # shorter runs are noise (the shortest real run is DFU arming's 50 ms)
# A blink burst counts only after an off this long (the code's pause, or the trace's quiet start),
# so a burst cut by the start of the trace or following another pattern is not miscounted.
_MIN_PAUSE_MS = BLINK_PAUSE_MS - 150

GROUP_OFF_MS = BLINK_OFF_MS + BLINK_PAUSE_MS  # between two groups of a report
REPORT_OFF_MS = GROUP_OFF_MS + 2 * BLINK_PAUSE_MS  # between two reports

# (kind, nominal on ms, nominal off ms) for one pulse.
_PULSES = (
    (DFU_ARMING, 50, 50),
    (ROLLBACK, 100, 400),
    (HEARTBEAT, 120, 880),
    (INSTALL, 400, 100),
    ('blink', BLINK_ON_MS, BLINK_OFF_MS),
    ('blink_end', BLINK_ON_MS, BLINK_OFF_MS + BLINK_PAUSE_MS),
)


@dataclass(frozen=True)
class LedSegment:
    kind: str
    start_us: int
    end_us: int
    repeats: int = 1  # pulses (or blink bursts) in the segment
    blinks: int = 0  # the N of an N-blink code

    @property
    def duration_s(self) -> float:
        return (self.end_us - self.start_us) / 1e6

    def describe(self) -> str:
        name = f'{self.blinks} blinks' if self.kind == BLINKS else self.kind
        return f'{name} x{self.repeats} at {self.start_us / 1e6:.3f}-{self.end_us / 1e6:.3f} s'


@dataclass
class _Run:
    level: int
    start_us: int
    end_us: int
    open_start: bool = False
    open_end: bool = False

    @property
    def ms(self) -> float:
        return (self.end_us - self.start_us) / 1000.0


def _runs(samples: Sequence[tuple[int, int]]) -> list[_Run]:
    """Constant-level runs, with each edge placed halfway between the two samples around it."""
    runs: list[_Run] = []
    for i, (t_us, level) in enumerate(samples):
        level = 1 if level else 0
        if not runs:
            runs.append(_Run(level, t_us, t_us, open_start=True))
        elif level != runs[-1].level:
            edge = (samples[i - 1][0] + t_us) // 2
            runs[-1].end_us = edge
            runs.append(_Run(level, edge, t_us))
        else:
            runs[-1].end_us = t_us
    if runs:
        runs[-1].open_end = True
    return runs


def _drop_glitches(runs: list[_Run]) -> list[_Run]:
    out: list[_Run] = []
    for run in runs:
        if out and not run.open_start and not run.open_end and run.ms < GLITCH_MS:
            # Fold the glitch into the run before it; the run after it then merges too.
            out[-1].end_us = run.end_us
            continue
        if out and out[-1].level == run.level:
            out[-1].end_us = run.end_us
            out[-1].open_end = run.open_end
            continue
        out.append(_Run(run.level, run.start_us, run.end_us, run.open_start, run.open_end))
    return out


def _tolerance(nominal_ms: float, slack_ms: float) -> float:
    return max(20.0, 0.25 * nominal_ms) + slack_ms


def _classify(on_ms: float, off_ms: float, slack_ms: float) -> str | None:
    best = None
    for kind, on_nom, off_nom in _PULSES:
        on_err, off_err = abs(on_ms - on_nom), abs(off_ms - off_nom)
        if on_err <= _tolerance(on_nom, slack_ms) and off_err <= _tolerance(off_nom, slack_ms):
            score = on_err / on_nom + off_err / off_nom
            if best is None or score < best[0]:
                best = (score, kind)
    return best[1] if best else None


def _slack_ms(samples: Sequence[tuple[int, int]]) -> float:
    gaps = sorted(b[0] - a[0] for a, b in zip(samples, samples[1:], strict=False))
    if not gaps:
        return 10.0
    return max(10.0, gaps[len(gaps) // 2] / 1000.0)


def decode(samples: Iterable[tuple[int, int]]) -> list[LedSegment]:
    """Classify a trace of `(uptime_us, level)` samples, in time order, into pattern segments."""
    ordered = sorted(samples)
    runs = _drop_glitches(_runs(ordered))
    slack = _slack_ms(ordered)
    tokens: list[LedSegment | None] = []  # None breaks a segment
    burst: list[_Run] = []
    burst_ok = False  # the burst follows a known pause, so its count is whole

    def end_burst(complete: bool, end_us: int) -> None:
        nonlocal burst, burst_ok
        if burst and complete and burst_ok:
            tokens.append(LedSegment(BLINKS, burst[0].start_us, end_us, 1, len(burst)))
        elif burst:
            tokens.append(None)
        burst = []

    for i, run in enumerate(runs):
        if run.level == 0:
            if run.ms >= STEADY_OFF_MS:
                end_burst(False, run.start_us)
                tokens.append(LedSegment(OFF, run.start_us, run.end_us))
            continue
        if run.ms >= STEADY_ON_MS:
            end_burst(False, run.start_us)
            tokens.append(LedSegment(ON, run.start_us, run.end_us))
            continue
        off = runs[i + 1] if i + 1 < len(runs) else None
        if run.open_start or off is None or off.open_end:
            # Cut by the trace: the pulse, or the off that classifies it, is incomplete.
            end_burst(False, run.start_us)
            tokens.append(None)
            continue
        kind = _classify(run.ms, off.ms, slack)
        if kind == 'blink':
            if not burst:
                burst_ok = i > 0 and runs[i - 1].ms >= _MIN_PAUSE_MS
            burst.append(run)
            continue
        if kind == 'blink_end':
            if not burst:
                burst_ok = i > 0 and runs[i - 1].ms >= _MIN_PAUSE_MS
            burst.append(run)
            end_burst(True, off.end_us)
            continue
        end_burst(False, run.start_us)
        tokens.append(LedSegment(kind, run.start_us, off.end_us) if kind else None)
    end_burst(False, runs[-1].end_us if runs else 0)

    segments: list[LedSegment] = []
    previous: LedSegment | None = None
    for token in tokens:
        if token is None:
            previous = None
            continue
        if (previous is not None and token.kind == previous.kind and token.blinks == previous.blinks
                and token.kind not in (OFF, ON)):
            merged = LedSegment(token.kind, previous.start_us, token.end_us, previous.repeats + 1, token.blinks)
            segments[-1] = merged
            previous = merged
            continue
        segments.append(token)
        previous = token
    return segments


@dataclass(frozen=True)
class GroupReport:
    """One whole report of digit groups."""
    groups: tuple[int, ...]  # the blinks of each group
    start_us: int
    end_us: int  # the end of its last blink


def decode_groups(samples: Iterable[tuple[int, int]]) -> list[GroupReport]:
    """The whole reports of digit groups in a trace, in time order.

    A report counts only between two pauses of the length that separates reports, so one that the trace
    cuts, or that holds a pulse or a pause of another length, is left out.
    """
    ordered = sorted(samples)
    runs = _drop_glitches(_runs(ordered))
    slack = _slack_ms(ordered)

    def near(ms: float, nominal: float) -> bool:
        return abs(ms - nominal) <= _tolerance(nominal, slack)

    reports: list[GroupReport] = []
    groups: list[int] | None = None  # None outside a report whose start is known
    blinks = start_us = 0
    for i, run in enumerate(runs):
        if run.level == 0:
            continue
        before = runs[i - 1] if i else None
        off = runs[i + 1] if i + 1 < len(runs) else None
        if before is not None and not before.open_start and near(before.ms, REPORT_OFF_MS):
            groups, blinks, start_us = [], 0, run.start_us
        if groups is None:
            continue
        if off is None or run.open_end or not near(run.ms, BLINK_ON_MS):
            groups = None
            continue
        blinks += 1
        if near(off.ms, BLINK_OFF_MS) and not off.open_end:
            continue
        groups.append(blinks)
        blinks = 0
        if near(off.ms, GROUP_OFF_MS) and not off.open_end:
            continue
        # A pause that the trace cuts is long enough once it can't be the one between two groups.
        if near(off.ms, REPORT_OFF_MS) or (off.open_end and off.ms > GROUP_OFF_MS + _tolerance(GROUP_OFF_MS, slack)):
            reports.append(GroupReport(tuple(groups), start_us, run.end_us))
        groups = None
    return reports


def number(groups: Iterable[int]) -> int | None:
    """The number that digit groups show, ten blinks for a zero; None when a group is no digit."""
    digits = list(groups)
    if not digits or any(not 1 <= digit <= 10 for digit in digits):
        return None
    return int(''.join(str(digit % 10) for digit in digits))


def find(segments: Iterable[LedSegment], kind: str, *, blinks: int | None = None, after_us: int | None = None,
         min_repeats: int = 1) -> LedSegment | None:
    """The first segment of `kind` (and blink count) starting at or after `after_us`, or None."""
    for segment in segments:
        if segment.kind != kind or segment.repeats < min_repeats:
            continue
        if blinks is not None and segment.blinks != blinks:
            continue
        if after_us is not None and segment.start_us < after_us:
            continue
        return segment
    return None


def summary(segments: Iterable[LedSegment]) -> str:
    return '; '.join(segment.describe() for segment in segments) or 'no pattern'
