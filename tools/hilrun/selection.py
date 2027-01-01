"""Which cases a run holds, on which images: targets, groups, case IDs and filters (hw_tests design §4).

A case is what `pytest --hil-collect` writes for it. A run holds pairs of a case and the runner's image it
runs on: the image that the case names, and `generic` too for those marked with it (hw_tests/D-82).
"""
from __future__ import annotations

from dataclasses import dataclass

from bench.boards import ADAPTERS, DEFAULT_KIND, PAIRS, adapter, main_kind, target_name
from bench.confirm import not_confirmed
from bench.groups import EVERYTHING, GROUPS

ALL = 'all'  # the target that names every connected main and pair
GENERIC = 'generic'  # the normal firmware on the generic S3 image
OTA_CASES = 'test_ota.py::'  # the OTA campaign, which installs a second image
WIRED = 'fixture'  # the equipment tag of the cases that drive or reset a board through its harness
ATTENDED_REASON = 'needs a person: pass --attended at a terminal'
FULL_ONLY_REASON = f'only in {EVERYTHING}'


def named_target(name):
    """The target that `s3`, `h723` or the name of a pair stands for, or None for a name of the inventory."""
    return name if name in PAIRS else next((kind for kind, board in ADAPTERS.items() if board.target == name), None)


def is_wired(case):
    return WIRED in case['needs']


def images_of(case, target):
    """The images of the main that a case can run on: none when the target doesn't have the case."""
    if 'bench' not in case['targets'] or target not in case.get('boards', (DEFAULT_KIND,)):
        return ()
    if case['generic'] and GENERIC in adapter(main_kind(target)).images:
        return (case['image'], GENERIC)
    return (case['image'],)


def case_id(target, node, image):
    return f'{target_name(target)} {node}@{image}'


@dataclass(frozen=True)
class Selection:
    """What was asked of one target, a main or a pair. `ids` are pairs of node ID and image, and stand in place of
    the groups."""
    target: str
    groups: tuple[str, ...] = ()
    images: tuple[str, ...] | None = None  # None: every image that the cases name
    generic: bool = False  # the cases marked with it also run on generic
    only: str | None = None  # a pytest -k expression, applied when the cases are collected
    ids: frozenset[tuple[str, str]] | None = None
    full: bool = True  # the full-only cases run too; without it they are listed as not run (hw_tests/D-81)

    def pick(self, cases):
        """The pairs of case and image, in the order of `cases`."""
        return [(case, image) for case in cases for image in images_of(case, self.target) if self._holds(case, image)]

    def _holds(self, case, image):
        if self.ids is not None and (case['nodeid'], image) not in self.ids:
            return False
        if self.groups and case['group'] not in self.groups:
            return False
        if self.ids is not None:
            return True
        if image == GENERIC:
            return self.generic
        return self.images is None or image in self.images


def by_groups(target, names, *, generic=False, only=None):
    """The cases of the named groups. `everything` also runs the full-only ones, and those marked `generic` there."""
    unknown = [name for name in names if name not in GROUPS and name != EVERYTHING]
    if unknown:
        raise ValueError(f'unknown group {", ".join(unknown)}; the groups are {", ".join((*GROUPS, EVERYTHING))}')
    if EVERYTHING in names:
        return Selection(target, tuple(GROUPS), generic=True, only=only)
    return Selection(target, tuple(name for name in GROUPS if name in names), generic=generic, only=only, full=False)


def parse_id(text):
    """`TARGET NODE[@IMAGE]` as (target, node, image or None)."""
    name, _, rest = text.strip().partition(' ')
    target = named_target(name)
    node, at, image = rest.strip().rpartition('@')
    if not at or image not in {name for board in ADAPTERS.values() for name in board.images}:
        node, image = rest.strip(), None
    if target is None or not node:
        raise ValueError(f'{text.strip()!r} is no case ID; expected TARGET NODE[@IMAGE], such as '
                         "'s3 test_core.py::test_hardware_smoke@normal'")
    return target, node, image


def read_ids(path, targets, cases):
    """The IDs in a file, one on each line, as {target: ids}. An ID that no case of these targets has is refused."""
    known = {target: {case['nodeid']: case for case in cases if images_of(case, target)} for target in targets}
    found, wrong = {target: set() for target in targets}, []
    for line in path.read_text(encoding='utf-8-sig').splitlines():
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        target, node, image = parse_id(line)
        if target not in targets:
            raise ValueError(f'{line.strip()!r} is not on the target of this run; name that target or {ALL!r}')
        case = known[target].get(node)
        if case is None or image is not None and image not in images_of(case, target):
            wrong.append(line.strip())
        else:
            found[target].add((node, image or case['image']))
    if wrong:
        raise ValueError(f'no case has the ID {", ".join(wrong)}')
    if not any(found.values()):
        raise ValueError(f'{path} names no case')
    return {target: frozenset(ids) for target, ids in found.items()}


def not_run_reasons(case, image, inventory, ports, *, target=None, confirmed=False, attended=False, full=True):
    """Why this bench doesn't run a selected case now: an empty list when it does. `target`: the pair, if the run is of
    one. `confirmed`: whether the wiring of the harness that holds the board is. `full` as in `Selection`."""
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
    if target in PAIRS and not ports['aux']:
        kind = PAIRS[target].aux
        reasons.append(f'{kind} console port unavailable' if inventory.aux_of(kind) else f'the bench file has no {kind}')
    if is_wired(case) and WIRED not in missing and not confirmed:
        reasons.append(not_confirmed(inventory.harness.name))
    if case['attended'] and not attended:
        reasons.append(ATTENDED_REASON)
    if drives or pool:
        reasons.extend(inventory.unattended_pin_reasons(drives))
    if pool:
        reasons.extend(inventory.pool_reasons(board.pools[pool[1]], pool[0]))
    return reasons
