"""The stored wiring confirmations (hw_tests/D-11, hw_tests/D-48, hw_tests/D-90): the user's yes to
one harness, for 12 hours.

One file `confirm-<harness>.json` for each harness, beside the shared `bench.lock`. It is for the wiring that the
bench file declared at the yes: any change of it ends the confirmation, and an ended one never comes back. Nothing
here asks or prints; `tools/hil.py confirm` and the runner's question do that.
"""
from __future__ import annotations

from dataclasses import asdict, dataclass, fields
from datetime import datetime, timedelta, timezone
from pathlib import Path

from .evidence import read_json, write_json
from .inventory import HARNESS_NAME_RE, BenchFile, Inventory, WiredHarness, digest, read_bench
from .lock import bench_lock_path, guard
from .wiring import harness_lines

HOURS = 12
SOURCES = ('terminal', 'vscode', 'agent')  # who passed the user's yes on


@dataclass(frozen=True)
class Confirmation:
    harness: str
    digest: str  # `wiring_digest` at the yes
    boards: tuple[str, ...]
    fixture: bool
    confirmed: str  # UTC, ISO 8601, like `expires`
    expires: str
    by: str
    ended: bool = False  # its 12 hours were found over; it stays only for a run that began with it

    def to_dict(self) -> dict:
        return dict(asdict(self), boards=list(self.boards))

    @classmethod
    def from_dict(cls, data: object) -> Confirmation:
        if not isinstance(data, dict) or set(data) != {item.name for item in fields(cls)}:
            raise ValueError('a wiring confirmation has other fields')
        texts = [data[key] for key in ('harness', 'digest', 'confirmed', 'expires', 'by')]
        if not (all(isinstance(text, str) for text in texts) and data['by'] in SOURCES
                and isinstance(data['boards'], list) and all(isinstance(name, str) for name in data['boards'])
                and type(data['fixture']) is bool and type(data['ended']) is bool):
            raise ValueError('malformed wiring confirmation')
        found = cls(**dict(data, boards=tuple(data['boards'])))
        if not timedelta(0) < _time(found.expires) - _time(found.confirmed) <= timedelta(hours=HOURS):
            raise ValueError(f'a wiring confirmation lasts at most {HOURS} hours')
        return found

    def shares(self, harness: WiredHarness) -> bool:
        return bool(harness.shares(self.boards, self.fixture))


def _time(text: str) -> datetime:
    found = datetime.fromisoformat(text)
    if found.tzinfo is None:
        raise ValueError(f'{text!r} has no time zone')
    return found


def _now() -> datetime:
    return datetime.now(timezone.utc)


def _path(name: str) -> Path:
    if not HARNESS_NAME_RE.fullmatch(name):
        raise ValueError(f'{name!r} is no harness name')
    return bench_lock_path().with_name(f'confirm-{name}.json')


def _guarded():
    """The guard of every change here, so that a withdrawal and a new file are one step for the other commands."""
    return guard(bench_lock_path().with_name('confirm.lock'))


def _stored() -> dict[Path, Confirmation | None]:
    """Every confirmation file; None for one that can't be read as the confirmation of its name."""
    found = {}
    for path in sorted(bench_lock_path().parent.glob('confirm-*.json')):
        try:
            record = Confirmation.from_dict(read_json(path))
            found[path] = record if path == _path(record.harness) else None
        except FileNotFoundError:
            continue
        except (OSError, ValueError):
            found[path] = None
    return found


def wiring_digest(bench: BenchFile, harness: WiredHarness) -> str:
    """SHA-256 of what the user confirms: the harness's lines; of each board on it the identity, the loose pins and the
    equipment; and the identity of the fixture. Notes, ports and `wired` don't count."""
    boards = {name: {key: bench.data['boards'][name].get(key) for key in ('device_id', 'harness', 'equipment')}
              for name in harness.holds() if name in bench.mains}
    aux = {}
    if harness.aux_boards:
        aux = {'board': bench.aux.board, 'peer_node': bench.aux.peer_node,
               'serials': [port and port.usb_serial for port in (bench.aux.console, bench.aux.peer_console)]}
    lines = {key: value for key, value in bench.data['harness'][harness.name].items() if key != 'wired'}
    return digest({'harness': {harness.name: lines}, 'boards': boards, 'aux': aux,
                   'fixture': bench.fixture.board_id if harness.uses_fixture else None})


def command(name: str) -> str:
    """How a person confirms a harness, for a message."""
    return f'python tools/hil.py confirm {name}'


def not_confirmed(name: str) -> str:
    """Why a wired case of this harness doesn't run."""
    return f'harness {name!r} is not confirmed: check its wires, then run `{command(name)}`'


def refusal(bench: BenchFile, name: str) -> str | None:
    """Why this harness can't be confirmed."""
    harness = bench.harnesses.get(name)
    if harness is None:
        known = ', '.join(sorted(bench.harnesses)) or 'none'
        return f'no harness {name!r} in {bench.path}; it has: {known}'
    if not harness.wired:
        return f'harness {name!r} is not wired: set wired = true in [harness.{name}] of {bench.path} first'
    powered = [board for board in harness.boards if bench.inventory(board).is_powered()]
    if powered:
        return (f'harness {name!r}: {", ".join(powered)} has a motor or a driver supply; powered tests stay attended, '
                'without a stored confirmation')
    return None


def _valid(bench: BenchFile, record: Confirmation) -> bool:
    """Whether the bench file still declares what was confirmed, whatever the time."""
    return (refusal(bench, record.harness) is None
            and record.digest == wiring_digest(bench, bench.harnesses[record.harness]))


def refresh(bench: BenchFile, now: datetime | None = None) -> dict[str, Confirmation]:
    """The confirmations that hold now, by harness. An ended one ends here for good: setting the bench file or the
    clock back doesn't bring it back. So every command that uses the wiring calls this, the bench scripts too.

    One that is only too old keeps its file, marked, because the 12 hours don't stop a run that began with it.
    """
    now = now or _now()
    if not _stored():
        return {}
    valid = {}
    with _guarded():
        for path, record in _stored().items():
            if record is None or not _valid(bench, record) or now < _time(record.confirmed):
                path.unlink(missing_ok=True)
            elif record.ended:
                continue
            elif now >= _time(record.expires):
                write_json(path, dict(record.to_dict(), ended=True))
            else:
                valid[record.harness] = record
    return valid


def held_by(inventory: Inventory) -> Confirmation | None:
    """The confirmation that holds now for the harness of this main, before a run or a pytest session begins."""
    bench = read_bench(inventory.path)
    held = refresh(bench)
    if bench.inventory(inventory.main.name).sha256 != inventory.sha256:
        raise ValueError(f'{inventory.path} changed since this command read it; start again')
    return held.get(inventory.harness.name)


def question(bench: BenchFile, name: str) -> dict:
    """What a dialog shows before the yes. Raises ValueError for a harness that can't be confirmed."""
    refused = refusal(bench, name)
    if refused:
        raise ValueError(refused)
    harness = bench.harnesses[name]
    return {
        'harness': name, 'boards': sorted(harness.holds()), 'fixture': harness.uses_fixture,
        'lines': harness_lines(bench, harness), 'withdraws': _withdrawn(harness), 'hours': HOURS,
        'digest': wiring_digest(bench, harness),
    }


def _withdrawn(harness: WiredHarness) -> list[str]:
    """The harnesses whose confirmation a yes to this one takes back (hw_tests/D-48)."""
    return [record.harness for record in _stored().values()
            if record and record.harness != harness.name and not record.ended and record.shares(harness)]


def confirm(path: Path, name: str, by: str, shown: str, now: datetime | None = None) -> Confirmation:
    """Store the user's yes to the wiring with the digest `shown`. First take back every other confirmation that
    shares a board or the fixture.

    The bench file at `path` is read again: a yes to a wiring that has changed since the question is refused.
    """
    if by not in SOURCES:
        raise ValueError(f'a confirmation comes from {", ".join(SOURCES)}, not {by!r}')
    now = now or _now()
    refresh(read_bench(path), now)
    with _guarded():
        bench = read_bench(path)
        refused = refusal(bench, name)
        if refused:
            raise ValueError(refused)
        harness = bench.harnesses[name]
        if wiring_digest(bench, harness) != shown:
            raise ValueError(f'the wiring of harness {name!r} changed in {bench.path} since the question; confirm it again')
        for other, record in _stored().items():
            if record is None or (record.harness != name and record.shares(harness)):
                other.unlink(missing_ok=True)
        record = Confirmation(name, shown, tuple(sorted(harness.holds())), harness.uses_fixture,
                              now.isoformat(timespec='seconds'), (now + timedelta(hours=HOURS)).isoformat(timespec='seconds'),
                              by)
        write_json(_path(name), record.to_dict())
    return record


def withdraw(name: str) -> bool:
    """Take a confirmation back, and return whether there was one. Needs no bench file."""
    path = _path(name)
    with _guarded():
        found = path.exists()
        path.unlink(missing_ok=True)
    return found


def still_confirmed(record: Confirmation, path: Path) -> bool:
    """Whether a run that began with this confirmation may go on: nobody took it back, confirmed another wiring, or
    changed the harness in the bench file at `path`, which ends it for good. Its 12 hours don't count any more
    (hw_tests/D-90)."""
    try:
        bench, file = read_bench(path), _path(record.harness)
        with _guarded():
            current = _stored().get(file)
            if current is None or not _valid(bench, current):
                file.unlink(missing_ok=True)
                return False
        return current.digest == record.digest
    except (OSError, ValueError):
        return False


def check_copy(record: Confirmation, inventory: Inventory) -> None:
    """Refuse a run's copy of its confirmation that isn't for the harness of this main as the bench file has it."""
    bench = read_bench(inventory.path)
    if record.harness != inventory.harness.name or not _valid(bench, record):
        raise ValueError(f'the confirmation of harness {record.harness!r} is not for the wiring of {inventory.main.name} '
                         f'in {inventory.path}')
