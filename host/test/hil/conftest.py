"""pytest HIL harness configuration, marker validation, deferral tracking, and fixtures."""
from __future__ import annotations

from contextlib import contextmanager, nullcontext
from dataclasses import dataclass
from pathlib import Path
import re
import sys
import time

import pytest

HIL_DIR = Path(__file__).resolve().parent
HOST_TEST_DIR = HIL_DIR.parent
REPO_ROOT = HIL_DIR.parents[2]
_TESTS_DIR = (HIL_DIR / 'tests').resolve()

if str(HOST_TEST_DIR) not in sys.path:
    sys.path.insert(0, str(HOST_TEST_DIR))

from bench import (
    BenchLock,
    BenchLockError,
    Device,
    Inventory,
    Vdev,
    load_inventory,
    preflight,
    preserve_layout,
    read_json,
    Snapshot,
    write_json,
)

from bench.auxes import AuxImage, aux_adapter
from bench.boards import ADAPTERS, CAPABILITIES, DEFAULT_KIND, PAIRS, Board, Pair, adapter, exclusion
from bench.confirm import Confirmation, check_copy, held_by, not_confirmed
from bench.documented import documented_inventory
from bench.fixture import Capability, ClockReading, FixtureClient, FixtureHello
from bench.groups import GROUPS
from bench.inventory import HARNESS_TAGS, KNOWN_TAGS, AuxBoard
from bench.ledger import load_ledger
from bench.lock import (
    BenchLockError as _FixtureLockError,
    board_lock_path,
    delegated_fixture_owner,
    delegated_owner,
    fixture_lock_path,
    recovery_path,
    require_recovered,
)
from bench.runner import RunnerLink
from bench.scenario import send
from bench.safety import check_identity, checked_board, verify_snapshot
from validation import workspace

VALID_IMAGES = ('normal', 'bench', 'hil-app')
VALID_TARGETS = ('vdev', 'bench')
# The S3 images of tools/s3_images.py (IMAGES; a hil-unit test keeps them equal);
# the HIL runner passes the one it built.
VALID_FIRMWARE = ('generic', 'r8-xip', 'r2-xip')
ATTENDED_REASON = 'needs a person: start it with tools/hil.py run --attended'
VDEV_KEY = pytest.StashKey[Vdev]()  # on the module whose `vdev` fixture runs
# full_only: not in a run of named groups (hw_tests/D-81). generic: also on the generic image (hw_tests/D-82).
# every_vdev: on vdev with every main's profile, not only with the default one (simulation/D-64).
_HIL_FLAGS = ('attended', 'full_only', 'generic', 'every_vdev')
_HIL_KWARGS = frozenset({'group', 'needs', 'image', 'drives', 'checklist', 'targets', 'pool', 'auxes', *_HIL_FLAGS})


@dataclass
class BenchContext:
    target: str
    cli_path: str
    vdev_path: str | None
    probe_async: str | None
    probe_link: str | None
    inventory: Inventory  # on vdev the documented harness, with nothing wired
    protocol_port: str | None
    fixture_port: str | None
    image: str
    evidence_root: Path
    ota_baseline: str | None
    ota_candidate: str | None
    allow_powered: bool

    @property
    def board(self) -> Board:
        """The adapter of the main board; on vdev that of the main whose profile it runs."""
        return adapter(self.inventory.main.kind)

    def pool(self, name: str) -> tuple[int, ...]:
        """The pins of a pool of the board that the inventory declares unconnected."""
        return self.inventory.pool_pins(self.board.pools[name])


@dataclass(frozen=True)
class AuxContext:
    """The aux of the run's pair, with the image that the runner put on it."""
    pair: Pair
    board: AuxBoard
    image: AuxImage
    inventory: Path
    log: Path

    @property
    def adapter(self):
        return aux_adapter(self.board.kind)

    def boot(self) -> dict:
        """What the aux says of its last boot, which must be one of the run's image."""
        found = self.adapter.read_boot(self.board.console)
        self.adapter.check_boot(self.image, found)
        return found

    def reset(self) -> None:
        """Reset it by software, without a line of the harness."""
        self.adapter.reset(self.inventory, self.log)


@dataclass
class FixtureSession:
    client: FixtureClient
    hello: FixtureHello
    session_clock_start: ClockReading


class EvidenceRecorder:
    """Per-test evidence directory, metrics, registered artifacts, and runtime deferral."""

    def __init__(self, directory: Path, nodeid: str, checklist: tuple[str, ...], config: pytest.Config):
        self.dir = directory
        self.dir.mkdir(parents=True, exist_ok=True)
        self.nodeid = nodeid
        self.checklist = list(checklist)
        self._config = config
        self.metrics: dict[str, object] = {}
        self.files: list[str] = []

    def path(self, name: str) -> Path:
        target = self.dir / name
        target.parent.mkdir(parents=True, exist_ok=True)
        rel = str(target.relative_to(self.dir))
        if rel not in self.files:
            self.files.append(rel)
        return target

    def metric(self, key: str, value: object) -> None:
        self.metrics[key] = value

    def register(self, file_path: Path | str) -> Path:
        p = Path(file_path)
        try:
            entry = str(p.relative_to(self.dir))
        except ValueError:
            entry = str(p)
        if entry not in self.files:
            self.files.append(entry)
        return p

    def defer(self, reason: str) -> None:
        self._config._hil_deferred.append(
            {
                'nodeid': self.nodeid,
                'reasons': [reason],
                'needs': [],
                'image': self._config.getoption('--image'),
                'drives': [],
                'checklist': self.checklist,
            }
        )
        pytest.skip(f'DEFERRED: {reason}')

    def flush(self) -> None:
        write_json(
            self.dir / 'evidence.json',
            {
                'nodeid': self.nodeid,
                'checklist': self.checklist,
                'metrics': self.metrics,
                'files': self.files,
            },
        )


class Person:
    """The person at the bench, for a case with attended=True. The time they take doesn't count as the case's."""

    def __init__(self, link: RunnerLink, nodeid: str):
        self._link, self._nodeid = link, nodeid

    def ask(self, text: str, choices: tuple[str, ...] = ('done',)) -> str:
        """Show `text` and return the choice. A stop of the run ends the case here."""
        return self._link.ask(self._nodeid, text, choices)


def _as_str_tuple(value: object, field_name: str, nodeid: str) -> tuple[str, ...]:
    if isinstance(value, str):
        raise pytest.UsageError(f'{nodeid}: @pytest.mark.hil {field_name} must be a tuple/list of strings, not str')
    if not isinstance(value, (tuple, list)) or not all(isinstance(v, str) and v for v in value):
        raise pytest.UsageError(f'{nodeid}: @pytest.mark.hil {field_name} must be a tuple/list of non-empty strings')
    return tuple(value)


def _sanitize_nodeid(nodeid: str) -> str:
    return re.sub(r'[^A-Za-z0-9._-]+', '_', nodeid).strip('_') or 'test'


def pytest_addoption(parser: pytest.Parser) -> None:
    group = parser.getgroup('hil', 'DriveLink HIL harness options')
    group.addoption('--target', choices=VALID_TARGETS, default='vdev', help='Test target: vdev or bench')
    group.addoption('--cli', default=None, help='Path to drivelink-cli binary')
    group.addoption('--vdev', default=None, help='Path to drivelink-vdev binary (vdev target only)')
    group.addoption('--vdev-board', choices=tuple(ADAPTERS), default=DEFAULT_KIND,
                    help='The main whose profile vdev runs (default %(default)s). Another than the default runs only '
                         'the cases marked every_vdev')
    group.addoption('--probe-async', default=None, help='Optional path to async_probe binary')
    group.addoption('--probe-link', default=None, help='Optional path to link_probe binary')
    group.addoption('--inventory', default=None, help='Path to bench.local.toml (bench target)')
    group.addoption('--board', default=None, help='Main-board inventory entry (bench target)')
    group.addoption('--pair', choices=tuple(PAIRS), default=None,
                    help='From hil.py: the main of this bench with its aux, whose cases run')
    group.addoption('--hil-collect', default=None, help='Export collected HIL metadata to JSON')
    group.addoption('--inventory-sha', default=None, help='Inventory SHA-256 verified by the runner')
    group.addoption('--image-sha', default=None, help='Expected full running ELF SHA for runner-managed tests')
    group.addoption('--image-slot', type=int, default=None, help='Expected active slot for runner-managed tests')
    group.addoption('--run-snapshot', default=None, help='Runner recovery snapshot for between-case checks')
    group.addoption('--image', choices=VALID_IMAGES, default='normal', help='Active firmware image on the bench board')
    group.addoption('--firmware', choices=VALID_FIRMWARE, default=None,
                    help='ESP32-S3 image the active firmware was built on (recorded in the evidence)')
    group.addoption('--evidence', default=None, help='Directory to store test evidence and deferred.json')
    group.addoption('--confirmation', default=None, metavar='FILE',
                    help='From hil.py: the wiring confirmation that its run began with. Without the runner the stored one '
                         'counts (tools/hil.py confirm)')
    group.addoption(
        '--allow-powered',
        action='store_true',
        help='Permit running against an inventory with driver_supply=true or motor=true (interactive TTY only)',
    )
    group.addoption(
        '--lock-held',
        action='store_true',
        help='Verify the parent runner owns the shared bench lock',
    )
    group.addoption('--lock-path', default=None, help='Override bench lock path (default build/hil/bench.lock)')
    group.addoption('--long', action='store_true', help='Run the clock cases for 180 s, not 75 s (hw_tests/D-32)')
    group.addoption('--attended', action='store_true',
                    help='From hil.py: a person is there, so start the cases that need one (hw_tests/D-49)')
    group.addoption('--runner-events', default=None, metavar='FILE',
                    help='From hil.py: append the events of the cases to FILE, take answers and a stop on stdin')
    group.addoption('--ota-baseline', default=None, help='Baseline firmware .bin for bench OTA test')
    group.addoption('--ota-candidate', default=None, help='Candidate firmware .bin for bench OTA test')
    group.addoption('--h723-images', default=None,
                    help='Folder with the H723 recovery images (normal.bin, one .bin for each of the adapter\'s '
                         'recovery_images, and memory_map.json); hil.py builds it for the recovery cases')


def pytest_configure(config: pytest.Config) -> None:
    config._hil_deferred = []
    config._hil_inventory = None
    config._hil_confirmation = None  # of the wired harness that holds the board
    config._hil_wired = False  # whether a wired case starts
    config._hil_stale_takeover = None
    config._hil_results = {}
    config._hil_guard_errors = {}
    config._hil_owner = None
    config._hil_link = None
    config._hil_aux = None  # the AuxContext of a pair

    if config.getoption('--allow-powered') and not sys.stdin.isatty():
        raise pytest.UsageError('--allow-powered requires an interactive terminal')
    if config.getoption('--confirmation') and not config.getoption('--lock-held'):
        raise pytest.UsageError('--confirmation is an option of tools/hil.py; confirm the harness with it instead')
    if config.getoption('--pair') and not config.getoption('--lock-held'):
        raise pytest.UsageError(f'tools/hil.py runs a pair: python tools/hil.py run {config.getoption("--pair")} aux')

    if config.getoption('--target') == 'bench':
        inv_opt = config.getoption('--inventory')
        try:
            inv_path = workspace.inventory_path(inv_opt)
        except workspace.WorkspaceError as error:
            raise pytest.UsageError(str(error)) from error
        try:
            inventory = load_inventory(inv_path, config.getoption('--board'))
        except (OSError, ValueError) as exc:
            raise pytest.UsageError(f'failed to load bench inventory {inv_path}: {exc}') from exc
        if inventory.is_powered() and not config.getoption('--allow-powered'):
            raise pytest.UsageError(
                'inventory declares driver_supply=true or motor=true; pass --allow-powered at an interactive terminal'
            )
        config._hil_inventory = inventory
        try:
            stored = held_by(inventory)  # under the runner too: a change of the wiring ends it for good
        except (ValueError, OSError) as exc:
            raise pytest.UsageError(str(exc)) from exc
        try:
            adapter(inventory.main.kind)
        except ValueError as exc:
            raise pytest.UsageError(str(exc)) from exc
        if config.getoption('--lock-held'):
            try:
                kind = inventory.main.kind
                path = board_lock_path(kind, config.getoption('--lock-path'))
                config._hil_owner = delegated_owner(path)
                if inventory.sha256 != config.getoption('--inventory-sha'):
                    raise ValueError('inventory changed after runner preflight')
                if inventory.unattended_pin_reasons(()):
                    raise ValueError('runner requires an unpowered, unloaded bench')
                if (not config.getoption('--run-snapshot') or not config.getoption('--image-sha')
                        or config.getoption('--image-slot') not in (0, 1)):
                    raise ValueError('runner requires a recovery snapshot and active image identity')
                record = read_json(recovery_path(path, kind))
                if (record['inventory_sha'] != inventory.sha256 or record['slot'] != config.getoption('--image-slot')
                        or record.get('kind', DEFAULT_KIND) != kind
                        or record.get('board', 'main') != inventory.main.name
                        or record['device_id'] != inventory.main.device_id
                        or Path(record['run']) / 'snapshot.json' != Path(config.getoption('--run-snapshot'))):
                    raise ValueError('runner recovery record does not match this session')
                if config.getoption('--pair'):
                    config._hil_aux = runner_aux(PAIRS[config.getoption('--pair')], inventory, record['run'])
                if config.getoption('--confirmation'):
                    confirmation = Confirmation.from_dict(read_json(config.getoption('--confirmation')))
                    check_copy(confirmation, inventory)
                    config._hil_confirmation = confirmation
            except (ValueError, OSError, RuntimeError, KeyError) as exc:
                raise pytest.UsageError(str(exc)) from exc
        else:
            config._hil_confirmation = stored

    if config.getoption('--runner-events'):
        config._hil_link = RunnerLink(config.getoption('--runner-events')).start()


def runner_aux(pair, inventory, run):
    """The aux that the runner put into this run, as its recovery record names it."""
    path = board_lock_path(pair.aux)
    delegated_owner(path)
    record, board = read_json(recovery_path(path, pair.aux)), inventory.aux_of(pair.aux)
    image = AuxImage.from_record(record['image'])
    if (pair.main != inventory.main.kind or board is None or record['run'] != run or image.transport != pair.bus
            or (record['board'], record['device_id']) != (board.name, board.device_id)):
        raise ValueError(f'the recovery record of the {pair.aux} does not match this session')
    return AuxContext(pair, board, image, inventory.path, Path(run) / 'aux-reset.log')


def pytest_sessionstart(session: pytest.Session) -> None:
    def stop():
        session.shouldstop = 'the run was stopped'

    if session.config._hil_link:
        session.config._hil_link.on_stop = stop


@contextmanager
def interruptible(item):
    """Where a stop of the runner may cut a case off: in its setup and its call, not in a teardown."""
    link = item.config._hil_link
    with link.in_case() if link else nullcontext():
        yield


@pytest.hookimpl(wrapper=True)
def pytest_runtest_setup(item):
    with interruptible(item):
        return (yield)


@pytest.hookimpl(wrapper=True)
def pytest_runtest_call(item):
    with interruptible(item):
        return (yield)


@pytest.hookimpl(wrapper=True)
def pytest_runtest_protocol(item):
    """Tell the runner when a case starts and when it has ended. One that was cut off doesn't end."""
    config = item.config
    if config._hil_link is None:
        return (yield)
    config._hil_link.emit('case-start', node=item.nodeid, time=time.time())
    result = yield
    config._hil_link.emit(
        'case-end', node=item.nodeid, phases=config._hil_results.get(item.nodeid, []),
        guard_error=config._hil_guard_errors.get(item.nodeid), waited_s=config._hil_link.waited.get(item.nodeid, 0),
        deferred=[reason for entry in config._hil_deferred if entry['nodeid'] == item.nodeid for reason in entry['reasons']])
    return result


def pytest_collection_modifyitems(config: pytest.Config, items: list[pytest.Item]) -> None:
    target = config.getoption('--target')
    active_image = config.getoption('--image')
    inventory: Inventory | None = config._hil_inventory
    ledger = load_ledger()

    for item in items:
        item_path = Path(str(item.path)).resolve()
        if item_path.is_relative_to(_TESTS_DIR):
            continue

        marker = item.get_closest_marker('hil')
        if marker is None:
            raise pytest.UsageError(f'{item.nodeid}: HIL test is missing @pytest.mark.hil(...)')
        if marker.args:
            raise pytest.UsageError(f'{item.nodeid}: @pytest.mark.hil accepts keyword arguments only')
        unknown = set(marker.kwargs) - _HIL_KWARGS
        if unknown:
            raise pytest.UsageError(f'{item.nodeid}: unknown @pytest.mark.hil argument(s): {", ".join(sorted(unknown))}')

        group = marker.kwargs.get('group')
        if not isinstance(group, str) or group not in GROUPS:
            raise pytest.UsageError(f'{item.nodeid}: @pytest.mark.hil group={group!r} is not one of {", ".join(GROUPS)}')
        flags = {name: marker.kwargs.get(name, False) for name in _HIL_FLAGS}
        for name, value in flags.items():
            if not isinstance(value, bool):
                raise pytest.UsageError(f'{item.nodeid}: @pytest.mark.hil {name}={value!r} is not True or False')
        attended = flags['attended']
        wanted = _as_str_tuple(marker.kwargs.get('needs', ('bare',)), 'needs', item.nodeid)
        strange = [name for name in wanted if name not in KNOWN_TAGS and name not in CAPABILITIES]
        if strange:
            raise pytest.UsageError(f'{item.nodeid}: @pytest.mark.hil needs names no equipment tag or board '
                                    f'capability: {", ".join(strange)}')
        needs = tuple(name for name in wanted if name in KNOWN_TAGS) or ('bare',)
        capabilities = tuple(name for name in wanted if name in CAPABILITIES)
        image = marker.kwargs.get('image', 'normal')
        if not isinstance(image, str) or image not in VALID_IMAGES:
            raise pytest.UsageError(f'{item.nodeid}: invalid @pytest.mark.hil image={image!r}')
        drives = _as_str_tuple(marker.kwargs.get('drives', ()), 'drives', item.nodeid)
        checklist = _as_str_tuple(marker.kwargs.get('checklist', ()), 'checklist', item.nodeid)
        targets = _as_str_tuple(marker.kwargs.get('targets', ('vdev', 'bench')), 'targets', item.nodeid)
        if not targets or not set(targets) <= set(VALID_TARGETS):
            raise pytest.UsageError(f'{item.nodeid}: invalid @pytest.mark.hil targets={targets!r}')

        pool = marker.kwargs.get('pool')
        if pool is not None and (
                not isinstance(pool, tuple) or len(pool) != 2 or type(pool[0]) is not int
                or not isinstance(pool[1], str) or pool[0] <= 0):
            raise pytest.UsageError(f'{item.nodeid}: invalid @pytest.mark.hil pool={pool!r}; '
                                    'expected (number of pins, pool name)')
        if flags['generic'] and (image != 'normal' or 'fixture' in needs or 'bench' not in targets):
            raise pytest.UsageError(f'{item.nodeid}: only an unwired bench case of the normal image can be generic=True')
        if flags['every_vdev'] and 'vdev' not in targets:
            raise pytest.UsageError(f'{item.nodeid}: only a vdev case can be every_vdev=True')
        auxes = _as_str_tuple(marker.kwargs.get('auxes', ()), 'auxes', item.nodeid)
        if not set(auxes) <= {pair.aux for pair in PAIRS.values()}:
            raise pytest.UsageError(f'{item.nodeid}: @pytest.mark.hil auxes={auxes!r} names an aux of no pair')
        if auxes and (group != 'aux' or targets != ('bench',) or flags['generic']):
            raise pytest.UsageError(f'{item.nodeid}: a case with auxes is a bench case of the group aux, without generic')
        metadata = dict(nodeid=item.nodeid, group=group, **flags, needs=needs, capabilities=capabilities, auxes=auxes,
                        image=image, drives=drives, checklist=checklist, targets=targets, pool=pool,
                        skipped=item.get_closest_marker('skip') is not None,
                        line=item.location[1] + 1)  # its first line, with its decorators
        metadata['boards'] = tuple(kind for kind, board in ADAPTERS.items()
                                   if 'bench' in targets and exclusion(board, metadata, ledger) is None)
        if auxes:  # its targets are the pairs, never a main alone (hw_tests/D-19)
            metadata['boards'] = tuple(name for name, pair in PAIRS.items()
                                       if pair.aux in auxes and pair.main in metadata['boards'])
            if pool or drives:
                raise pytest.UsageError(f'{item.nodeid}: a case with auxes names no pins; the harness has them')
        for kind in metadata['boards'] if not auxes else ():
            if pool and len(ADAPTERS[kind].pools.get(pool[1], ())) < pool[0]:
                raise pytest.UsageError(f'{item.nodeid}: {kind} has no pool {pool!r}')
            if drives and needs != ('bare',) and ADAPTERS[kind].drives_only_bare:
                raise pytest.UsageError(f'{item.nodeid}: a case that drives pins of the {kind} may need no equipment')
        item._hil_metadata = metadata
        if not attended and 'person' in item.fixturenames:
            raise pytest.UsageError(f'{item.nodeid}: a case that uses `person` needs attended=True')

        if target not in targets:
            item.add_marker(pytest.mark.skip(reason=f'target={target} (only for {", ".join(targets)})'))
            continue

        if target == 'vdev':
            board = adapter(config.getoption('--vdev-board'))
            lacking = board.lacks(capabilities)
            if lacking:
                item.add_marker(pytest.mark.skip(reason=f'{board.kind} has no ' + ', '.join(lacking)))
                continue
            if board.kind != DEFAULT_KIND and not flags['every_vdev']:
                item.add_marker(pytest.mark.skip(reason=f'vdev runs it as {DEFAULT_KIND} only (every_vdev)'))
                continue

        reasons: list[str] = []
        if attended and not (config._hil_link and config.getoption('--attended')):
            reasons.append(ATTENDED_REASON)
        if target == 'bench' and inventory is not None:
            board = adapter(inventory.main.kind)
            excluded = exclusion(board, metadata, ledger)
            if auxes and config.getoption('--pair') not in metadata['boards']:
                excluded = f'runs on a pair: python tools/hil.py run {"|".join(metadata["boards"])} aux'
            if excluded:
                item.add_marker(pytest.mark.skip(reason=excluded))
                continue
            missing_tags = inventory.missing_tags(needs)
            if missing_tags:
                reasons.append('missing-tag: ' + ', '.join(missing_tags))
            if image != active_image:
                reasons.append(f'image: requires {image}, active {active_image}')
            wired = not HARNESS_TAGS.isdisjoint(needs)
            if wired and not missing_tags and config._hil_confirmation is None:
                reasons.append(not_confirmed(inventory.harness.name))
            if drives or pool:
                reasons.extend(inventory.unattended_pin_reasons(drives))
                if pool:
                    reasons.extend(inventory.pool_reasons(board.pools[pool[1]], pool[0]))
        if reasons:
            config._hil_deferred.append(
                {
                    'nodeid': item.nodeid,
                    'reasons': reasons,
                    'needs': list(needs),
                    'image': image,
                    'drives': list(drives),
                    'checklist': list(checklist),
                }
            )
            item.add_marker(pytest.mark.skip(reason='DEFERRED: ' + '; '.join(reasons)))
        elif target == 'bench' and wired:
            config._hil_wired = True


def pytest_collection_finish(session):
    output = session.config.getoption('--hil-collect')
    if output:
        write_json(Path(output), [item._hil_metadata for item in session.items
                                  if hasattr(item, '_hil_metadata')])


@pytest.hookimpl(hookwrapper=True)
def pytest_runtest_makereport(item, call):
    result = yield
    report = result.get_result()
    module = item.getparent(pytest.Module)
    vdev = module.stash.get(VDEV_KEY, None) if module else None
    if report.failed and vdev is not None:
        # The module's vdev stops after its last test, so pytest would show
        # its stderr with that test, or not at all if that one passed.
        report.sections.append(('module vdev stderr', vdev.stderr_tail))
    item.config._hil_results.setdefault(item.nodeid, []).append({
        'phase': report.when, 'outcome': report.outcome, 'start': report.start, 'stop': report.stop,
        'duration_s': report.duration,
        'detail': report.longreprtext[-6000:] if report.longrepr else '',
        **(failure_of(call.excinfo) if report.failed else {}),
    })


def failure_of(excinfo):
    """The message of a failure, and the last line of ours that it passed through."""
    ours = [entry for entry in excinfo.traceback
            if Path(entry.path).is_relative_to(REPO_ROOT) and 'site-packages' not in Path(entry.path).parts]
    place = dict(file=Path(ours[-1].path).relative_to(REPO_ROOT).as_posix(), line=ours[-1].lineno + 1) if ours else {}
    return {'message': excinfo.exconly()[:2000], **place}


def pytest_terminal_summary(terminalreporter, exitstatus: int, config: pytest.Config) -> None:
    deferred = getattr(config, '_hil_deferred', [])
    if deferred:
        terminalreporter.section('HIL deferred tests')
        for entry in deferred:
            terminalreporter.write_line(f"{entry['nodeid']}: {'; '.join(entry['reasons'])}")


@pytest.hookimpl(wrapper=True)
def pytest_sessionfinish(session: pytest.Session, exitstatus: int):
    """Write the results after the last fixture is torn down: a case that was cut off restores its layout there."""
    try:
        return (yield)
    finally:
        write_results(session, exitstatus)


def write_results(session: pytest.Session, exitstatus: int) -> None:
    evidence_opt = session.config.getoption('--evidence')
    if not evidence_opt:
        return
    root = Path(evidence_opt)
    root.mkdir(parents=True, exist_ok=True)
    deferred = getattr(session.config, '_hil_deferred', [])
    write_json(
        root / 'deferred.json',
        {
            'target': session.config.getoption('--target'),
            'image': session.config.getoption('--image'),
            'firmware': session.config.getoption('--firmware'),
            'deferred': deferred,
        },
    )
    write_json(
        root / 'session.json',
        {
            'target': session.config.getoption('--target'),
            'image': session.config.getoption('--image'),
            'firmware': session.config.getoption('--firmware'),
            'exitstatus': int(exitstatus),
            'deferred_count': len(deferred),
            'stale_lock_takeover': getattr(session.config, '_hil_stale_takeover', None),
            'lock': session.config._hil_owner.to_dict() if session.config._hil_owner else None,
            'results': session.config._hil_results,
            'guard_errors': session.config._hil_guard_errors,
            'waited': session.config._hil_link.waited if session.config._hil_link else {},
        },
    )


@pytest.fixture(scope='session')
def bench(request: pytest.FixtureRequest, tmp_path_factory: pytest.TempPathFactory):
    config = request.config
    target = config.getoption('--target')
    explicit_cli = config.getoption('--cli')
    cli = workspace.host_cli_path(explicit_cli)
    if explicit_cli is None and not cli.is_file():
        pytest.fail(f'host CLI missing: {cli}; build the host or pass --cli')
    cli_path = str(cli)

    evidence_opt = config.getoption('--evidence')
    evidence_root = Path(evidence_opt) if evidence_opt else tmp_path_factory.mktemp('hil-evidence')
    evidence_root.mkdir(parents=True, exist_ok=True)

    options = {name: config.getoption(f'--{name.replace("_", "-")}') for name in (
        'probe_async', 'probe_link', 'image', 'ota_baseline', 'ota_candidate', 'allow_powered')}
    options.update(cli_path=cli_path, evidence_root=evidence_root)

    if target == 'vdev':
        vdev_path = config.getoption('--vdev')
        if not vdev_path:
            pytest.fail('--vdev is required for --target vdev')
        yield BenchContext(
            target='vdev',
            vdev_path=vdev_path,
            inventory=documented_inventory(config.getoption('--vdev-board')),
            protocol_port=None,
            fixture_port=None,
            **options,
        )
        return

    inventory: Inventory = config._hil_inventory
    lock = None
    if not config._hil_owner:
        lock = BenchLock(board_lock_path(inventory.main.kind, config.getoption('--lock-path')))
        try:
            lock.acquire()
        except BenchLockError as exc:
            pytest.exit(str(exc), returncode=3)
        config._hil_stale_takeover = lock.stale_takeover

    try:
        if lock is not None:
            require_recovered(lock.path, inventory.main.kind)
            if config._hil_wired and held_by(inventory) is None:
                pytest.exit(not_confirmed(inventory.harness.name), returncode=3)  # it ended while this waited to start
        protocol_port = inventory.main.protocol.resolve()

        def optional_fixture_port(spec):
            try:
                return spec.resolve_port() if spec else None
            except RuntimeError:
                return None

        fixture_port = optional_fixture_port(inventory.fixture) if inventory.has_tag('fixture') else None
        context = BenchContext(
            target='bench',
            vdev_path=None,
            inventory=inventory,
            protocol_port=protocol_port,
            fixture_port=fixture_port,
            **options,
        )
        if lock is not None:
            with pytest.MonkeyPatch.context() as env:
                env.setenv(context.board.lock_env, str(lock.path))
                yield context
        else:
            yield context
    finally:
        if lock is not None:
            lock.release()


@pytest.fixture(scope='module')
def vdev_control(tmp_path_factory: pytest.TempPathFactory) -> Path:
    """The scenario file of the module's vdev."""
    return tmp_path_factory.mktemp('scenario') / 'scenario'


@pytest.fixture(scope='module')
def vdev(request: pytest.FixtureRequest, bench: BenchContext, vdev_control: Path):
    if bench.target != 'vdev':
        pytest.skip('vdev fixture is only available for --target vdev')
    assert bench.vdev_path is not None
    with Vdev(bench.vdev_path, '--board', bench.board.vdev_board, '--scenario-file', vdev_control) as process:
        request.node.stash[VDEV_KEY] = process
        if bench.board.vdev_uart_pins:
            run_on_uart(Device(bench.cli_path, process.endpoint))
        yield process


def run_on_uart(cli: Device) -> None:
    """Move a board to its UART link, on the default pins, for good."""
    cli('set', '0:0:51=uart')
    cli.reboot(save=True)
    cli('link-confirm')


@pytest.fixture
def scenario(vdev: Vdev, vdev_control: Path):
    """Sends an action to the module's vdev and waits until it ran (host/vdev/README.md, Scenario controls)."""
    return lambda action: send(vdev_control, action)


@pytest.fixture
def bare(request: pytest.FixtureRequest, bench: BenchContext):
    """A main with nothing attached: takes vdev's motors and SPI auxes away for the case. A bench board is bare
    by its inventory."""
    if bench.target != 'vdev':
        yield
        return
    act = request.getfixturevalue('scenario')
    parts = ('motor', 'spi')
    for part in parts:
        act(f'{part}-unplug all')
    try:
        yield
    finally:
        for part in parts:
            act(f'{part}-replug all')


def bench_device(ctx: BenchContext) -> Device:
    """The bench board of the run."""
    main = ctx.inventory.main
    return adapter(main.kind).device(ctx.cli_path, main, ctx.protocol_port, inventory=ctx.inventory)


@pytest.fixture(autouse=True)
def verify_hardware_case(request):
    config = request.config
    metadata = getattr(request.node, '_hil_metadata', None)
    if config.getoption('--target') != 'bench' or not metadata:
        yield
        return
    ctx = request.getfixturevalue('bench')
    if ctx.image == 'hil-app':
        yield
        return
    if not (config._hil_owner or metadata['drives'] or metadata['pool'] or ctx.board.checks_every_case):
        yield
        return
    dev = bench_device(ctx)
    snap_path = config.getoption('--run-snapshot')
    snapshot = Snapshot.from_json(read_json(snap_path)) if config._hil_owner else None

    def verify():
        try:
            _, _, ota = checked_board(dev, ctx.inventory.main.device_id, ctx.inventory.main.kind)
            if snapshot:
                if (ota['elf_sha256'] != config.getoption('--image-sha')
                        or ota['running_slot'] != config.getoption('--image-slot')):
                    raise RuntimeError('unexpected active firmware or OTA slot between HIL cases')
                verify_snapshot(dev, snapshot)
        except Exception as exc:
            config._hil_guard_errors[request.node.nodeid] = str(exc)
            request.session.shouldstop = 'bench preflight or cleanup failed'
            raise

    verify()
    yield
    if snapshot:
        verify()


@pytest.fixture(scope='module')
def device(request: pytest.FixtureRequest, bench: BenchContext) -> Device:
    if bench.target == 'vdev':
        vdev_proc = request.getfixturevalue('vdev')
        dev = Device(bench.cli_path, vdev_proc.endpoint)
        dev.connect()
        return dev

    assert bench.protocol_port is not None
    dev = bench_device(bench)
    info = dev.connect()
    check_identity(info, bench.inventory.main.device_id, bench.inventory.main.kind)
    if info['flags'] & 11:
        raise RuntimeError(f"preflight refused dirty/invalid/safe-mode board flags={info['flags']:#x}")
    status = dev('status')
    if status['arm_state'] != 0:
        raise RuntimeError(f"preflight refused armed/faulted board arm_state={status['arm_state']}")
    return dev


@pytest.fixture
def aux(request: pytest.FixtureRequest) -> AuxContext:
    """The aux of a case that names `auxes`."""
    found = request.config._hil_aux
    assert found is not None, 'only a case with auxes has one'
    return found


@pytest.fixture
def layout(device: Device):
    info, snapshot = preflight(device)
    with preserve_layout(device, info, snapshot):
        yield info, snapshot


@pytest.fixture
def evidence(request: pytest.FixtureRequest, bench: BenchContext):
    marker = request.node.get_closest_marker('hil')
    checklist = tuple(marker.kwargs.get('checklist', ())) if marker else ()
    test_dir = bench.evidence_root / _sanitize_nodeid(request.node.nodeid)
    recorder = EvidenceRecorder(test_dir, request.node.nodeid, checklist, request.config)
    try:
        yield recorder
    finally:
        recorder.flush()


@pytest.fixture
def person(request: pytest.FixtureRequest) -> Person:
    return Person(request.config._hil_link, request.node.nodeid)


@pytest.fixture(scope='session')
def fixture(request: pytest.FixtureRequest, bench: BenchContext) -> FixtureSession:
    if bench.target != 'bench':
        pytest.skip('fixture is only available for --target bench')
    reasons = bench.inventory.fixture_qualification_reasons()
    if not bench.inventory.has_tag('fixture'):
        reasons.insert(0, 'missing equipment tag: fixture')
    elif request.config._hil_confirmation is None:
        reasons.insert(0, not_confirmed(bench.inventory.harness.name))
    if reasons:
        pytest.fail('; '.join(reasons))
    if not bench.fixture_port:
        pytest.fail('qualified fixture port unavailable')
    assert bench.inventory.fixture is not None and bench.inventory.fixture.board_id is not None

    fix_lock_path = fixture_lock_path()
    lock = None
    if request.config._hil_owner:
        try:
            delegated_fixture_owner(fix_lock_path)
        except _FixtureLockError as exc:
            pytest.fail(str(exc))
    else:
        lock = BenchLock(fix_lock_path, command='pytest fixture')
        try:
            lock.acquire()
        except _FixtureLockError as exc:
            pytest.fail(str(exc))

    client = None
    try:
        client = FixtureClient(bench.fixture_port).open()
        hello = client.hello(expected_board_id=bench.inventory.fixture.board_id)
        required_caps = (
            Capability.RESET_LINES | Capability.SELF_QUAL | Capability.CAPTURE
            | Capability.GPIO | Capability.QUADRATURE | Capability.CLOCK | bench.board.fixture_capabilities
        )
        if (hello.capabilities & required_caps) != required_caps:
            pytest.fail(f'fixture capabilities {hello.capabilities:#x} missing required bits {required_caps:#x}')
        session_clock_start = client.get_clock()
        yield FixtureSession(client=client, hello=hello, session_clock_start=session_clock_start)
    finally:
        try:
            if client is not None:
                client.close()
        finally:
            if lock is not None:
                lock.release()
