"""Which cases a run holds, on which images: targets, groups, case IDs and filters (hw_tests design §4).

A case is what `pytest --hil-collect` writes for it. A run holds pairs of a case and the runner's image it
runs on: the image that the case names, and `generic` too for those marked with it (hw_tests/D-82).
"""
from __future__ import annotations

from dataclasses import dataclass

from bench.boards import ADAPTERS, DEFAULT_KIND, adapter
from bench.groups import EVERYTHING, GROUPS

ALL = 'all'  # the target that names every connected main
GENERIC = 'generic'  # the normal firmware on the generic S3 image
OTA_CASES = 'test_ota.py::'  # the OTA campaign, which installs a second image
WIRED = 'fixture'  # the equipment tag of the cases that drive or reset a board through its harness
ATTENDED_REASON = 'needs a person: pass --attended at a terminal'
FULL_ONLY_REASON = f'only in {EVERYTHING}'
WIRED_REASON = 'wired: verify the wiring, then pass --confirm-pins'


def target_kind(target):
    """The board kind that `s3` or `h723` names, or None for a name of the inventory."""
    return next((kind for kind, board in ADAPTERS.items() if board.target == target), None)


def is_wired(case):
    return WIRED in case['needs']


def images_of(case, kind):
    """The images a case can run on, on this board: none when the board doesn't have the case."""
    if 'bench' not in case['targets'] or kind not in case.get('boards', (DEFAULT_KIND,)):
        return ()
    if case['generic'] and GENERIC in adapter(kind).images:
        return (case['image'], GENERIC)
    return (case['image'],)


def case_id(kind, node, image):
    return f'{adapter(kind).target} {node}@{image}'


@dataclass(frozen=True)
class Selection:
    """What was asked of one board. `ids` are pairs of node ID and image, and stand in place of the groups."""
    kind: str
    groups: tuple[str, ...] = ()
    images: tuple[str, ...] | None = None  # None: every image that the cases name
    generic: bool = False  # the cases marked with it also run on generic
    only: str | None = None  # a pytest -k expression, applied when the cases are collected
    ids: frozenset[tuple[str, str]] | None = None
    full: bool = True  # the full-only cases run too; without it they are listed as not run (hw_tests/D-81)
    without: frozenset[str] = frozenset()  # checklist IDs whose cases the rules for changed paths leave out

    def pick(self, cases):
        """The pairs of case and image, in the order of `cases`."""
        return [(case, image) for case in cases for image in images_of(case, self.kind) if self._holds(case, image)]

    def _holds(self, case, image):
        if self.without.intersection(case['checklist']):
            return False
        if self.ids is not None and (case['nodeid'], image) not in self.ids:
            return False
        if self.groups and case['group'] not in self.groups:
            return False
        if self.ids is not None:
            return True
        if image == GENERIC:
            return self.generic
        return self.images is None or image in self.images


def by_groups(kind, names, *, generic=False, only=None):
    """The cases of the named groups. `everything` also runs the full-only ones, and those marked `generic` there."""
    unknown = [name for name in names if name not in GROUPS and name != EVERYTHING]
    if unknown:
        raise ValueError(f'unknown group {", ".join(unknown)}; the groups are {", ".join((*GROUPS, EVERYTHING))}')
    if EVERYTHING in names:
        return Selection(kind, tuple(GROUPS), generic=True, only=only)
    return Selection(kind, tuple(name for name in GROUPS if name in names), generic=generic, only=only, full=False)


def parse_id(text):
    """`TARGET NODE[@IMAGE]` as (kind, node, image or None)."""
    target, _, rest = text.strip().partition(' ')
    kind = target_kind(target)
    node, at, image = rest.strip().rpartition('@')
    if not at or image not in {name for board in ADAPTERS.values() for name in board.images}:
        node, image = rest.strip(), None
    if kind is None or not node:
        raise ValueError(f'{text.strip()!r} is no case ID; expected TARGET NODE[@IMAGE], such as '
                         "'s3 test_core.py::test_hardware_smoke@normal'")
    return kind, node, image


def read_ids(path, kinds, cases):
    """The IDs in a file, one on each line, as {kind: ids}. An ID that no case of these boards has is refused."""
    known = {kind: {case['nodeid']: case for case in cases if images_of(case, kind)} for kind in kinds}
    found, wrong = {kind: set() for kind in kinds}, []
    for line in path.read_text(encoding='utf-8-sig').splitlines():
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        kind, node, image = parse_id(line)
        if kind not in kinds:
            raise ValueError(f'{line.strip()!r} is not on the target of this run; name that target or {ALL!r}')
        case = known[kind].get(node)
        if case is None or image is not None and image not in images_of(case, kind):
            wrong.append(line.strip())
        else:
            found[kind].add((node, image or case['image']))
    if wrong:
        raise ValueError(f'no case has the ID {", ".join(wrong)}')
    if not any(found.values()):
        raise ValueError(f'{path} names no case')
    return {kind: frozenset(ids) for kind, ids in found.items()}


def not_run_reasons(case, image, inventory, ports, *, confirm_pins=False, attended=False, full=True):
    """Why this bench doesn't run a selected case now: an empty list when it does. `full` as in `Selection`."""
    board = adapter(inventory.main.kind)
    needs, drives, pool = case['needs'], case['drives'], case['pool']
    reasons = []
    if case['full_only'] and not full:
        reasons.append(FULL_ONLY_REASON)
    if set(needs) & {'aux-pair', 'motor', 'servo', 'imu'} or image not in board.images:
        reasons.append('needs equipment that the runner does not handle yet')
    missing = inventory.missing_tags(needs)
    if missing:
        reasons.append('missing equipment: ' + ', '.join(missing))
    if not ports['main']:
        reasons.append('main protocol port unavailable')
    if is_wired(case) and not confirm_pins:
        reasons.append(WIRED_REASON)
    if case['attended'] and not attended:
        reasons.append(ATTENDED_REASON)
    if drives or pool:
        reasons.extend(inventory.unattended_pin_reasons(drives))
    if pool and len(inventory.pool_pins(board.pools[pool[1]])) < pool[0]:
        reasons.append(f'needs {pool[0]} eligible unconnected GPIOs for pool check')
    return reasons
