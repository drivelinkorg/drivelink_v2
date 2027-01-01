"""Which cases a change needs: from the changed paths, by areas.toml and by the source of the test files (hw_tests/D-79).

The CI path map says which mains a path concerns, areas.toml which cases are about it, and `uses` which cases
use a changed test file.
"""
from __future__ import annotations

from dataclasses import dataclass, field
import subprocess

from bench.boards import DEFAULT_KIND, PAIRS, adapter
from validation import state

from . import areas, free
from .listing import other_checks
from .selection import GENERIC, Selection, images_of, is_wired
from .uses import BENCH, HIL, RAW, Uses, holds, is_test_file

TEST_FILES = 'Test files'  # stands in the report beside the areas, as does the next
NO_AREA = 'No area'
FIRMWARE = 'firmware/'


@dataclass
class Changed:
    """What changed since `base` and the cases it selects on one main: `selection` is None without any."""
    kind: str
    base: str
    worktree: bool
    files: list[str]
    selection: Selection | None = None
    areas: dict[str, list[str]] = field(default_factory=dict)  # the files of each area that selected cases
    free: dict[str, str] = field(default_factory=dict)  # the paths that need no hardware test, with the reason
    uncovered: list[str] = field(default_factory=list)  # in a firmware build or a bench script, but in no case
    by_hand: list[str] = field(default_factory=list)  # paths of other_checks.toml
    notes: list[str] = field(default_factory=list)
    reason: str = ''

    def to_dict(self):
        return {name: getattr(self, name) for name in (
            'base', 'worktree', 'files', 'areas', 'free', 'uncovered', 'by_hand', 'notes', 'reason')}

    def lines(self):
        """The report as text, after a line for the reason."""
        table, hand = areas.load(), {check['path']: check for check in other_checks()}
        found = [f'{self.board}: {self.reason}', *(f'  {name}: {", ".join(paths)}' for name, paths in self.areas.items())]
        for why in dict.fromkeys(self.free.values()):
            found.append(f'  free ({why}): {", ".join(path for path, reason in self.free.items() if reason == why)}')
        for path in self.uncovered:
            area = table.find(path)
            why = area.reason if area and area.reason else 'no case of this main uses it'
            found.append(f'  not covered: {path} ({why})')
        found += [f'  by hand: {hand[path]["name"]}: {hand[path]["command"]}' for path in self.by_hand]
        return [*found, *(f'  NOTE {note}' for note in self.notes)]

    @property
    def board(self):
        return adapter(self.kind).target


def _decode_nul_paths(raw):
    text = raw.decode('utf-8', 'replace') if isinstance(raw, (bytes, bytearray)) else raw
    return [item for item in text.split('\0') if item]


def changed_files(base, *, worktree=False):
    """Return sorted POSIX repo-relative paths changed since `base...HEAD` (plus working tree when requested)."""
    # --no-renames lists both sides of a rename, so a moved file counts where it was too.
    paths = set(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z', f'{base}...HEAD')))
    if worktree:
        paths.update(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z', '--cached')))
        paths.update(_decode_nul_paths(state.git('diff', '--name-only', '--no-renames', '-z')))
        paths.update(_decode_nul_paths(state.git('ls-files', '-z', '--others', '--exclude-standard')))
    return sorted(paths)


def _read_git(base, worktree):
    """The changed paths, and the judge that knows both sides of them."""
    try:
        return changed_files(base, worktree=worktree), free.judge(base, worktree=worktree)
    except (OSError, subprocess.CalledProcessError) as exc:
        detail = getattr(exc, 'stderr', b'') or b''
        if isinstance(detail, (bytes, bytearray)):
            detail = detail.decode('utf-8', 'replace')
        raise RuntimeError(f'git failed: {detail.strip() or exc}; name the groups instead') from exc


class _Rules:
    """The rules for one main, and the pairs of case and image they have selected so far."""

    def __init__(self, found, cases, uses):
        self.found, self.uses, self.table = found, uses, areas.load()
        self.every_case = cases
        self.cases = [case for case in cases if images_of(case, found.kind)]
        self.checks = [check['path'] for check in other_checks()]
        self.ids = set()
        self.on_pairs = {name for case in cases if case['auxes'] for name in case['checklist']}

    def _take(self, name, path, cases):
        """Select these cases for a path. Returns whether there were any."""
        chosen = {(case['nodeid'], case['image']) for case in cases}
        if chosen:
            self.ids |= chosen
            self.found.areas.setdefault(name, []).append(path)
        return bool(chosen)

    def _by_hand(self, paths):
        self.found.by_hand += [path for path in paths if path not in self.found.by_hand]

    def _on_pairs(self, path, cases):
        """Name the pairs of this main whose cases concern a path: they are run by their group."""
        names = [name for name, pair in PAIRS.items()
                 if pair.main == self.found.kind and any(case['auxes'] and name in case['boards'] for case in cases)]
        if names:
            self.found.notes.append(f'{path} concerns cases of a main with an aux, which this does not select: '
                                    f'hil.py run {"|".join(names)} aux')

    def _about(self, ids):
        return [case for case in self.cases if set(ids) & set(case['checklist'])]

    def path(self, path):
        area = self.table.find(path)
        if path in self.checks:
            self._by_hand([path])
        if is_test_file(path):
            self._test_file(path, area)
        elif area is None:
            self._unknown(path, areas.mains_that_build(path))
        if area is not None:
            self._area(path, area)

    def _unknown(self, path, builds):
        """A path that no area holds: doubt selects every unwired case of a main that may be built from it."""
        if self.found.kind in builds or not builds and path.startswith(FIRMWARE):
            where = 'a firmware build' if builds else FIRMWARE
            self._take(NO_AREA, path, [case for case in self.cases if not is_wired(case)])
            self.found.notes.append(f'{path} is in {where} but in no area of tools/hilrun/areas.toml: '
                                    'every unwired case of this main is selected')

    def _area(self, path, area):
        kind, builds = self.found.kind, areas.mains_that_build(path)
        built = kind in builds and not area.every_main
        if set(area.cases) <= self.on_pairs:  # none, or only on a main with an aux, which this doesn't select
            self._by_hand(area.by_hand)
            self._on_pairs(path, [case for case in self.every_case if set(area.cases) & set(case['checklist'])])
            if built and not area.by_hand:
                self.found.uncovered.append(path)
            return
        # What no firmware build reads concerns each main that has the cases: the fixture, or the shared harness.
        if not area.concerns(kind) or builds and not built and not area.every_main:
            return
        self._by_hand(area.by_hand)
        about = self._about(area.cases)
        if built:
            if not about and not area.by_hand:
                self.found.uncovered.append(path)
            about += self._about([self.table.startup[kind]])
        self._take(area.name, path, about)

    def _test_file(self, path, area):
        """The cases that use a changed test file, on the mains of its area if it has one."""
        if area is not None and not area.concerns(self.found.kind):
            return
        users = [case for case in self.every_case if holds(self.uses.by_case(case['nodeid']), path)]
        if path not in self.uses.shared:
            self._on_pairs(path, users)
        if self._take(TEST_FILES, path, [case for case in self.cases if case in users]):
            return
        if any(case['boards'] for case in users) or area is not None or path in self.checks:
            return  # covered on the other main, by the area, or by hand
        by_hand = [script for script in self.checks if is_test_file(script) and holds(self.uses.by_script(script), path)]
        self._by_hand(by_hand)
        if not by_hand and (users or path.startswith((f'{HIL}/', f'{BENCH}/', f'{RAW}/'))):
            self.found.uncovered.append(path)

    def generic(self, paths):
        """Changes that affect the generic image repeat the selected cases marked for it (hw_tests/D-82)."""
        if GENERIC in adapter(self.found.kind).images and any(areas.matches(path, self.table.generic) for path in paths):
            self.ids |= {(case['nodeid'], GENERIC) for case in self.cases
                         if (case['nodeid'], case['image']) in self.ids and case['generic']}


def _count(number, what):
    return f'{number} {what}{"" if number == 1 else "s"}'


def _reason(found, pairs):
    since = f'{_count(len(found.files), "changed file")} since {found.base}'
    if not pairs:
        return f'no case for {since}'
    wired = sum(is_wired(case) for case, _ in pairs)
    used = {image for _, image in pairs}
    images = ', '.join(image for image in adapter(found.kind).images if image in used)
    return f'{_count(len(pairs), "case")} on {images} for {since}' + (f', {wired} wired' if wired else '')


def select_changed(base, cases, *, worktree=False, files=None, kind=DEFAULT_KIND, uses=None, judge=None):
    """The cases of one main, among the collected `cases`, that the paths changed since `base` need.

    A failing git raises RuntimeError: guessing could hide a needed run. With `files` in place of git's paths,
    nothing is free without a `judge`.
    """
    if files is None:
        paths, judge = _read_git(base, worktree)
    else:
        paths = sorted(set(files))
    found = Changed(kind, base, bool(worktree), paths)
    rules = _Rules(found, cases, uses or Uses())
    counted = [path for path in paths if not areas.matches(path, rules.table.ignored)]
    if judge is not None:
        found.notes += judge.notes
        found.free = {path: why for path in counted if (why := judge.why(path))}
        counted = [path for path in counted if path not in found.free]
    for path in counted:
        rules.path(path)
    rules.generic(counted)
    pairs = []
    if rules.ids:
        found.selection = Selection(kind, ids=frozenset(rules.ids))
        pairs = found.selection.pick(cases)
    found.reason = _reason(found, pairs)
    return found
