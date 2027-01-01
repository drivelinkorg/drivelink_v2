"""The coverage ledger of the hardware tests, `host/test/hil/coverage.toml` (hw_tests/D-64).

`[cases]` counts the cases that prove each checklist ID on each target: vdev, a main, or a main with an aux
(`bench.boards.PAIRS`). `[gaps.<board>]` names the
shared IDs a board does not run yet: it keeps them from being selected there and is the parity table.
`[retired]` gives the reason for an ID, or for one target of it (`"ID@target"`), that is gone.

A case here is the metadata that `pytest --hil-collect` writes.
"""
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
import re
import tomllib

LEDGER = Path(__file__).resolve().parents[1] / 'hil' / 'coverage.toml'
VDEV = 'vdev'


@dataclass(frozen=True)
class Ledger:
    cases: dict[str, dict[str, int]] = field(default_factory=dict)
    gaps: dict[str, dict[str, str]] = field(default_factory=dict)
    retired: dict[str, str] = field(default_factory=dict)

    def gap(self, kind, checklist):
        """Why board `kind` does not run a case with these IDs yet, or None."""
        found = [self.gaps.get(kind, {}).get(name) for name in checklist]
        return next((reason for reason in found if reason), None)


def load_ledger(path=LEDGER):
    data = tomllib.loads(Path(path).read_text(encoding='utf-8'))
    unknown = set(data) - {'cases', 'gaps', 'retired'}
    if unknown:
        raise ValueError(f'{path}: unknown table(s): {", ".join(sorted(unknown))}')
    ledger = Ledger(data.get('cases', {}), data.get('gaps', {}), data.get('retired', {}))
    texts = [(f'gaps.{kind}.{name}', text) for kind, rows in ledger.gaps.items() for name, text in rows.items()]
    for name, text in [*texts, *((f'retired.{name}', text) for name, text in ledger.retired.items())]:
        if not isinstance(text, str) or not text.strip():
            raise ValueError(f'{path}: {name} needs a reason')
    return ledger


def count(cases):
    """{checklist ID: {target: number of cases}} of the collected cases, sorted. A skipped case proves nothing."""
    found = Counter()
    for case in cases:
        if case.get('skipped'):
            continue
        targets = [VDEV] if VDEV in case['targets'] else []
        targets += case['boards'] if 'bench' in case['targets'] else []
        found.update((name, target) for name in case['checklist'] for target in targets)
    result = {}
    for name, target in sorted(found, key=lambda key: (key[0], key[1] != VDEV, key[1])):
        result.setdefault(name, {})[target] = found[name, target]
    return result


def lost(ledger, counted):
    """IDs and targets of the ledger that no case proves any more and that `[retired]` does not name."""
    gone = []
    for name, targets in ledger.cases.items():
        if name not in counted:
            gone += [] if name in ledger.retired else [name]
        else:
            gone += [key for target in targets if target not in counted[name]
                     and (key := f'{name}@{target}') not in ledger.retired]
    return gone


def problems(ledger, cases, kinds):
    """What differs between the ledger and the collected cases, one line each."""
    counted = count(cases)
    found = [f'{case["nodeid"]} names no checklist ID' for case in cases if not case['checklist']]
    found += [f'{name} is proved by no case and has no line in [retired]' for name in lost(ledger, counted)]
    for name in sorted({*ledger.cases, *counted}):
        before, now = ledger.cases.get(name, {}), counted.get(name, {})
        if before != now:
            found.append(f'{name}: the ledger has {before or "no row"}, the cases give {now or "none"}')
    for key in ledger.retired:
        name, _, target = key.partition('@')
        if name in counted and (not target or target in counted[name]):
            found.append(f'[retired] names {key}, which a case still proves')
    for case in cases:
        if 'bench' not in case['targets'] or case.get('skipped') or case['auxes']:
            continue  # a case with an aux runs on its pairs, which are no matter of parity
        for kind in kinds:
            # A gap on one ID, or a missing image, leaves out the whole case.
            if kind not in case['boards'] and (not case['capabilities'] or ledger.gap(kind, case['checklist'])):
                found += [f'{case["nodeid"]} does not run on {kind}, but {name} has no line in [gaps.{kind}]'
                          for name in case['checklist']
                          if name not in ledger.gaps.get(kind, {}) and kind not in counted.get(name, {})]
    for kind, rows in ledger.gaps.items():
        if kind not in kinds:
            found.append(f'[gaps.{kind}] is no main board of bench.boards')
        found += [f'[gaps.{kind}] names {name}, which no case proves' for name in rows if name not in counted]
        found += [f'[gaps.{kind}] names {name}, which {kind} runs' for name in rows if kind in counted.get(name, {})]
    return found


def rewrite(text, counted):
    """The ledger's text with new `[cases]` rows; everything else stays as it is."""
    def key(target):  # a bare key of TOML, or the name of a pair
        return target if re.fullmatch(r'[\w-]+', target) else f'"{target}"'

    rows = ''.join(f'{name} = {{ {", ".join(f"{key(target)} = {number}" for target, number in targets.items())} }}\n'
                   for name, targets in counted.items())
    new, changed = re.subn(r'(?ms)^\[cases\]\n.*?(?=^\[|^#|\Z)', lambda _: f'[cases]\n{rows}\n', text, count=1)
    if not changed:
        raise ValueError('the ledger has no [cases] table')
    return new


def update(cases, path=LEDGER):
    """Write the counts of the collected cases. Refuses while an ID or target is lost without a reason."""
    ledger, counted = load_ledger(path), count(cases)
    gone = lost(ledger, counted)
    if gone:
        raise ValueError('no case proves these any more; give each a reason in [retired]: ' + ', '.join(gone))
    text = Path(path).read_text(encoding='utf-8')
    new = rewrite(text, counted)
    if new != text:
        Path(path).write_text(new, encoding='utf-8', newline='\n')
    return new != text


def parity(ledger, kinds):
    """The shared IDs that a main board lacks, as text."""
    lines = []
    for kind in kinds:
        rows = ledger.gaps.get(kind, {})
        lines.append(f'{kind}: {len(rows)} shared IDs not run yet')
        lines += [f'  {name}: {reason}' for name, reason in rows.items()]
    return '\n'.join(lines)
