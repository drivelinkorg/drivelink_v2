#!/usr/bin/env python3
"""Run and review the DriveLink hardware tests.

hilrun/ holds the parts: the selection, the changed paths, the kept runs and the list.
"""
from __future__ import annotations

import argparse
from collections import Counter
from contextlib import ExitStack, nullcontext
from dataclasses import dataclass, replace
import datetime
import functools
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from time import sleep
import traceback

import bench_fw
from validation import config, workspace

ROOT = config.ROOT
HOST_TEST = ROOT / 'host' / 'test'
HIL = HOST_TEST / 'hil'
HARDWARE_LOG = ROOT / 'plans' / 'hardware-log.md'
sys.path.insert(0, str(HOST_TEST))

from bench import Snapshot, load_inventory, read_json, restore, save_recovery, wait_until, write_json
from bench.auxes import AUXES
from bench.boards import ADAPTERS, DEFAULT_KIND, PAIRS, TARGETS, adapter, file_sha, main_kind, target_name
from bench.confirm import still_confirmed
from bench.console import capture
from bench.groups import EVERYTHING, GROUPS
from bench.inventory import list_boards, read_bench
from bench.ledger import LEDGER, load_ledger, parity, problems, update
from bench.lock import (FIXTURE_LOCK_ENV, FIXTURE_OWNER_ENV, OWNER_ENV, BenchLock, BenchLockError,
                        bench_lock_path, board_lock_path, fixture_lock_path, read_lock, recovery_path,
                        require_recovered, resource_lock_path)
from bench.ota_return import REBOOT_TIMEOUT_S, bring_back, is_home
from bench.runner import wait_for_child
from bench.safety import check_identity, checked_board, snapshot_board, verify_snapshot
from bench.swd_dump import summarize
from bench.uart_hil import open_ready
from hilrun import child, full_bench, history, listing, pair as pairs, wiring
from hilrun.changed import select_changed
from hilrun.child import GRACE_S
from hilrun.events import LONG_RUN, Events, Stopped, event_stream
from hilrun.selection import (ALL, GENERIC, OTA_CASES, Selection, by_groups, case_id, images_of, is_wired, not_run_reasons,
                              named_target, read_ids)
from hilrun.session import Session

CONFIRMATION = 'confirmation.json'  # the run's copy of the wiring confirmation, for its pytest sessions
EXIT = {'pass': 0, 'pass-after-rerun': 0, 'fail': 1, 'pending': 2, 'deferred': 2, 'stopped': 2, 'error': 3}
WORST = (0, 2, 1, 3)  # exit codes, the worst last: a run of two boards ends with the worst one
INTERRUPTED = 'interrupted'  # the error of a run that Ctrl+C ended
LONG_RUN_S = 300  # a client is asked before a longer run (hw_tests/D-39)
RECOVERY_GRACE_S = 120  # for a stopped recovery case: it installs the normal image again, which takes up to 45 s
UNTIMED_S = 10  # what a case without a known time counts for there
ERRORS = (OSError, ValueError, RuntimeError, KeyError, TypeError, AssertionError, config.Unavailable,
          subprocess.SubprocessError)  # that end a command with a message and exit code 3
# A pytest session of one image. The longest is the H723's on `normal` with `everything --long`: about 1450 s,
# 370 s of them its clock cases and 300 s its OTA case, so this leaves more than a third in reserve.
SESSION_TIMEOUT_S = 2700
RECOVERY_SESSION_TIMEOUT_S = 3 * 3600  # the recovery cases run several installs each, near-capacity one included
RESET_NOTE = ('The loader was holding; the fixture double NRST brought it into ROM DFU '
              '(multi_controller/D-150).')
PYTEST = [sys.executable, '-m', 'pytest', '-c', str(HIL / 'pytest.ini'), '-p', 'no:cacheprovider']


def timestamp():
    return datetime.datetime.now(datetime.timezone.utc)


def output(argv):
    return subprocess.check_output(argv, cwd=ROOT, encoding='utf-8', timeout=15).strip()


def kept_runs(target, lock_path=None):
    """Where the runs of this target keep their folders."""
    return board_lock_path(main_kind(target), lock_path).parent


def runs_root(lock_path=None):
    """Run folders sit beside the shared lock, so they outlive a worktree."""
    return bench_lock_path(lock_path).parent


def begin_report(asked, runs):
    """Make the run folder and its report. `asked` says what was selected, and how."""
    now = timestamp()
    head = output(['git', 'rev-parse', 'HEAD'])
    git = {'sha': head, 'branch': output(['git', 'rev-parse', '--abbrev-ref', 'HEAD']),
           'dirty': bool(output(['git', 'status', '--porcelain']))}
    runs.mkdir(parents=True, exist_ok=True)
    while True:
        run_id = f'{timestamp():%Y%m%d-%H%M%S}-{head[:7]}'
        directory = runs / run_id
        try:
            directory.mkdir()
            break
        except FileExistsError:
            sleep(.1)
    return directory, {'schema': 2, 'run': {'id': run_id, 'git': git, **asked, 'started': now.isoformat(), 'ended': None,
                                           'stopped': None},
                       'bench': {}, 'boards': {}, 'tests': [], 'questions': [], 'stacks': {}, 'artifacts': [],
                       'restore': {'attempted': False}, 'errors': [], 'verdict': 'pending'}


def invoke(argv, logfile, *, timeout, env=None, link=None):
    return child.run(argv, logfile, cwd=ROOT, timeout=timeout, env=env, link=link)


def collect(directory, expression):
    path = directory / 'collection.json'
    argv = [*PYTEST, str(HIL), '--ignore=' + str(HIL / 'tests'), '--collect-only',
            '--hil-collect', str(path)]
    if expression:
        argv += ['-k', expression]
    code = invoke(argv, directory / 'collect.log', timeout=60)
    if code not in (0, 5):
        tail = (directory / 'collect.log').read_text(encoding='utf-8', errors='replace').splitlines()[-15:]
        raise RuntimeError('\n'.join([f'pytest collection exited {code}', *tail]))
    return read_json(path)


def collected_cases(expression=None):
    with tempfile.TemporaryDirectory() as folder:
        return collect(Path(folder), expression)


def needs_ota_candidate(rows):
    """Whether a pending row is the OTA case, which needs a second image beside its own."""
    return any(row['id'].startswith(OTA_CASES) and row['verdict'] != 'deferred' for row in rows)


@dataclass(frozen=True)
class OtaPair:
    """The two images that an OTA case installs in turn: it starts and ends on `baseline` (hw_tests/D-83)."""
    baseline: bench_fw.AppImage
    candidate: bench_fw.AppImage

    def to_record(self):
        return {name: dict(file=image.path.name, sha256=file_sha(image.path), elf_sha=image.elf_sha)
                for name, image in (('baseline', self.baseline), ('candidate', self.candidate))}


def recorded_pair(record, directory, board):
    """The images that the session of a recovery record may have left on the board, or None.

    The restore may write the baseline, so files that differ from the record are refused.
    """
    images = {}
    for name, saved in (record.get('ota_pair') or {}).items():
        path = directory / saved['file']
        if not path.is_file() or file_sha(path) != saved['sha256']:
            raise ValueError(f'{path} is missing or differs from the OTA image that the recovery record names')
        images[name] = board.read_image(path)
        if images[name].elf_sha != saved['elf_sha']:
            raise ValueError(f'{path} is not the OTA image that the recovery record names')
    return OtaPair(**images) if images else None


def wait_for_ota_boot(device, board, pair):
    """Give a cut-off OTA case time to come back over USB alone, before anything reaches for the fixture.

    A board whose port goes away at a reboot has none while its loader copies an image.
    """
    if pair and not board.keeps_port:
        try:
            device.connect(timeout=REBOOT_TIMEOUT_S)
        except AssertionError:
            pass  # the restore tells what is wrong


def test_row(case, image, reasons):
    return dict(id=case['nodeid'], image=image, group=case['group'], checklist=case['checklist'],
                verdict='deferred' if reasons else 'pending', reasons=reasons,
                attempts=[], metrics={}, evidence=[], duration_s=0, rerun=False)


def connected_port(resolve):
    """The port that `resolve` returns, or None if it isn't there now (an explicit port may not exist)."""
    from serial.tools.list_ports import comports

    try:
        port = resolve()
    except RuntimeError:
        return None
    return port if port.casefold() in {found.device.casefold() for found in comports()} else None


def available_ports(inventory, target=None):
    """The ports that are there now, or None for each. The aux of a pair is at `aux`, wired or not."""
    aux = inventory.aux_of(PAIRS[target].aux) if target in PAIRS else None
    return {'main': connected_port(inventory.main.protocol.resolve) if inventory.main.protocol else None,
            **{wired.name: connected_port(wired.console.resolve) for wired in inventory.wired_auxes()},
            **({'aux': aux and connected_port(aux.console.resolve)} if target in PAIRS else {}),
            'fixture': connected_port(inventory.fixture.resolve_port) if inventory.fixture else None}


def cli_defaults(args):
    suffix = '.exe' if os.name == 'nt' else ''
    build = workspace.host_cli_path().parents[1]
    cli = workspace.host_cli_path(args.cli)
    if not cli.is_file():
        raise ValueError(f'host CLI missing: {cli}; build the host or supply --cli')
    probes = {}
    for name in ('async', 'link'):
        option = getattr(args, f'probe_{name}', None)
        path = option or build / 'test' / f'{name}_probe{suffix}'
        if option and not path.is_file():
            raise ValueError(f'probe missing: {path}')
        if path.is_file():
            probes[name] = path.resolve()
    return cli.resolve(), probes


def host_env():
    try:
        return workspace.host_runtime_env()  # Qt's MinGW runtime for the host programs
    except workspace.WorkspaceError as error:
        raise SystemExit(f'hil: {error}') from None


def stack_reference(path, kind=DEFAULT_KIND):
    reference = read_json(path)
    modes = set(adapter(kind).stack_images)
    if (not isinstance(reference, dict) or set(reference) != modes
            or any(not isinstance(tasks, dict) or any(not name or type(value) is not int or value <= 1024
                       for name, value in tasks.items()) for tasks in reference.values())):
        raise ValueError(f'stack baseline for {kind} requires {sorted(modes)} maps of tasks to free bytes above 1024')
    return reference


class GuardedFlash:
    """A SlotFlash whose writes are recorded in the shared recovery record first.

    `mutated` turns true before any write or pytest batch can change the board,
    and goes back only when the flash child refused before opening the port.
    """

    def __init__(self, flash, guard, record):
        self.flash, self.guard, self.record = flash, guard, record

    @property
    def port(self):
        return self.flash.port

    def mark(self, value):
        if self.record.get('mutated') is not value:
            self.record['mutated'] = value
            write_json(self.guard, self.record)

    @property
    def used(self):
        return getattr(self.flash, 'used', None)

    @property
    def allow_existing_dfu(self):
        return self.flash.allow_existing_dfu

    @allow_existing_dfu.setter
    def allow_existing_dfu(self, value):
        self.flash.allow_existing_dfu = value

    def write(self, slot, image):
        """Write `image` and return the slot the board runs afterwards.

        An H723 OTA install flips the logical slot (multi_controller/D-140), so the recovery
        record follows it; the S3 writers and DFU keep the slot.
        """
        before = self.record.get('mutated', True)
        self.mark(True)
        try:
            new_slot = self.flash.write(slot, image)
        except bench_fw.FlashNotStarted:
            self.mark(before)
            raise
        if new_slot is not None and new_slot != slot:
            self.record['slot'] = new_slot
            write_json(self.guard, self.record)
            return new_slot
        return slot


def runner_kind(target, inventory=None):
    """The kind of board that TARGET names: `s3`, `h723` or a main of the inventory. The S3 without one."""
    if target is None:
        return DEFAULT_KIND
    kind = named_target(target) or load_inventory(workspace.inventory_path(inventory), target).main.kind
    if kind not in ADAPTERS:
        mains = ' and the '.join(board.title for board in ADAPTERS.values())
        raise ValueError(f'board {target!r} is an {kind}; the HIL runner drives the {mains} '
                         '(flash the F411 with tools/bench_fw.py f411)')
    return kind


def selected_kind(args):
    if args.target == ALL or args.target in PAIRS:
        raise ValueError(f'{args.command} takes one board, not {args.target!r}')
    return runner_kind(args.target, args.inventory)


def selected_target(args):
    """The target that a command names: a main, or a pair."""
    if args.target not in PAIRS:
        return selected_kind(args)
    if getattr(args, 'changed', None) is not None:
        raise ValueError('--changed selects cases of a main alone; name the groups of a pair')
    return args.target


def inventory_of(kind, inventory=None):
    return load_inventory(workspace.inventory_path(inventory), of_kind=kind)


def device_for(board, cli, port, transcript):
    return adapter(board.kind).device(cli, board, port, transcript=transcript, env=host_env())


def board_unchanged(device, snapshot, slot, original_sha, kind=DEFAULT_KIND):
    """Verify the board still runs its preflight app, slot and saved layout."""
    _, _, ota = checked_board(device, snapshot.device_id, kind)
    if ota['running_slot'] != slot or ota['elf_sha256'] != original_sha:
        raise RuntimeError('board firmware or active slot differs from preflight')
    verify_snapshot(device, snapshot)


class Run:
    """One run of one target, a main or a pair: what `selection` picks from the collected `cases`."""

    def __init__(self, args, directory, report, selection, cases=(), events=None, held=None):
        self.args, self.directory, self.report = args, directory, report
        self.events = events or Events()
        self.held = held or wiring.RunWiring()
        self.confirmation = None  # of the harness, as this run began with it
        self.wired = frozenset()  # the wired cases that it starts
        self.selection, self.cases = selection, cases
        self.aux = None  # the AuxSide of a pair
        self.inventory = self.device = self.lock = self.fixture_lock = self.snapshot = self.flash = None
        self.images = {}
        self.ota_pairs = {}  # image -> OtaPair, for each image that the OTA case runs on
        self.active = None
        self.slot = None
        self.guard = None
        self.recovery = {}  # what `guard` holds, once the run may change the board
        self.target = selection.target
        self.kind = main_kind(self.target)
        self.at = dict(phase='preflight', image=None, case=None)  # where a stop finds the run

    @property
    def board(self):
        return adapter(self.kind)

    def log(self, message):
        with (self.directory / 'runner.log').open('a', encoding='utf-8') as stream:
            stream.write(f'{timestamp().isoformat()} {message}\n')

    def note(self, message):
        self.events.note(message)
        self.log(message)

    def error(self, exc):
        self.report['errors'].append(str(exc))
        self.events.error(exc)
        self.log(f'ERROR {exc}')

    def phase(self, name, text, image=None):
        """Begin a part of the run, unless the run was asked to stop. A restore always begins."""
        if name != 'restore':
            self.events.check()
            self.at = dict(phase=name, image=image, case=None)
        self.events.emit('phase', target=target_name(self.target), phase=name, image=image, text=text)
        self.log(text)

    def execute(self, lock):
        self.lock = lock
        args = self.args
        self.phase('preflight', f'{target_name(self.target)}: checking the bench')
        inventory = inventory_of(self.kind, args.inventory)
        board = inventory.main
        require_recovered(lock.path, self.kind)
        self.report['bench'] = dict(name=inventory.name, inventory_sha=inventory.sha256,
                                    harness=inventory.harness.name, tags=inventory.equipment.tags, confirmation=None)
        owner = lock.info.to_dict()
        owner.pop('token')
        stale = lock.stale_takeover
        if stale is not None:
            previous = stale['previous'].copy()
            previous.pop('token')
            stale = dict(stale, previous=previous)
        self.report['bench'].update(lock=owner, stale_takeover=stale)
        reasons = inventory.unattended_pin_reasons(())
        if reasons:
            raise RuntimeError('; '.join(reasons))
        self.confirmation = self.held.current(inventory)
        if self.confirmation:
            self.report['bench']['confirmation'] = self.confirmation.to_dict()
            write_json(self.directory / CONFIRMATION, self.confirmation.to_dict())
        rows = self.report['tests']
        write_json(self.directory / 'collection.json', self.cases)
        cases = self.selection.pick(self.cases)
        ports = available_ports(inventory, self.target)
        self.report['boards']['main'] = dict(kind=self.kind, name=board.name, device_id=board.device_id,
                                             port=ports['main'], images=[])
        for case, image in cases:
            rows.append(test_row(case, image, not_run_reasons(
                case, image, inventory, ports, target=self.target, confirmed=self.confirmation is not None, attended=args.attended,
                full=self.selection.full)))
        if self.board.missing_port_note and not ports['main']:
            self.report['run']['note'] = self.board.missing_port_note
        if not any(row['verdict'] == 'pending' for row in rows):
            return
        if self.target in PAIRS:
            self.aux = pairs.AuxSide(self)
        with self.aux.taken(lock, inventory, ports['aux']) if self.aux else nullcontext():
            self.start(inventory, ports, cases)

    def start(self, inventory, ports, cases):
        """Check and build under the locks of the boards, then run the sessions and restore."""
        args, lock, board, rows = self.args, self.lock, inventory.main, self.report['tests']
        pending_fixture = [
            case for (case, _), row in zip(cases, rows, strict=True)
            if is_wired(case) and row['verdict'] == 'pending'
        ]
        self.wired = frozenset(case['nodeid'] for case in pending_fixture)
        if pending_fixture:
            needs_signals = any(not self.board.is_recovery(case['nodeid'])
                                for case in pending_fixture)
            fix_reasons = inventory.fixture_qualification_reasons(signals=needs_signals)
            if not ports.get('fixture'):
                fix_reasons.append('fixture CDC port unavailable')
            if fix_reasons:
                raise RuntimeError('qualified fixture coverage failure: ' + '; '.join(fix_reasons))
            assert inventory.fixture is not None
            self.report['boards']['fixture'] = dict(
                board_id=inventory.fixture.board_id,
                port=ports['fixture'],
            )
        cli, self.probes = cli_defaults(args)
        # Recovery needs this exact CLI: a later run may rebuild the checkout it came from.
        self.cli = retain_cli(cli, self.directory)
        self.inventory = inventory
        self.device = device_for(board, self.cli, ports['main'], self.directory / 'runner-cli.jsonl')
        info, instances, ota = checked_board(self.device, board.device_id, self.kind)
        self.active, self.slot = ota['elf_sha256'], ota['running_slot']
        self.snapshot = snapshot_board(self.device, info, instances)
        baseline = args.stack_baseline or HIL / self.board.stack_baseline
        stack_reference(baseline, self.kind)
        self.stack_file = self.directory / 'stack_baseline.json'
        shutil.copyfile(baseline, self.stack_file)

        flash, artifacts = self.prepare_flash(ports['main'], rows)
        if self.aux:
            self.aux.build(self.begin_build)
        self.events.check()
        snapshot_file = self.directory / 'snapshot.json'
        save_recovery(snapshot_file, self.snapshot)
        _, _, current = checked_board(self.device, board.device_id, self.kind)
        if (current['running_slot'], current['elf_sha256']) != (self.slot, self.active):
            raise RuntimeError('board firmware or active slot changed during the builds')
        verify_snapshot(self.device, self.snapshot)
        self.guard = recovery_path(lock.path, self.kind)
        command = [sys.executable, str(Path(__file__).resolve()), 'recover', self.board.target,
                   '--lock-path', str(lock.path)]
        self.recovery = dict(run=str(self.directory.resolve()), inventory=str(inventory.path),
                             inventory_sha=inventory.sha256, device_id=board.device_id, board=board.name,
                             kind=self.kind, cli=str(self.cli), cli_sha256=file_sha(self.cli), slot=self.slot,
                             normal_sha=self.images['normal'].elf_sha, original_sha=self.active, mutated=False,
                             **artifacts, ota_pair=None, command=subprocess.list2cmdline(command))
        self.flash = GuardedFlash(flash, self.guard, self.recovery)
        with ExitStack() as fix_stack:
            if pending_fixture:
                # Acquire fixture.lock strictly after bench.lock and release it before bench.lock.
                self.fixture_lock = fix_stack.enter_context(
                    BenchLock(fixture_lock_path(), command=lock.info.command)
                )
            # Only now: a busy fixture ends the run before anything changed the board, so it leaves no record.
            write_json(self.guard, self.recovery)
            try:
                if self.aux:
                    self.aux.flash()
                self.run_sessions(rows)
            finally:
                try:
                    self.restore()
                except BaseException:  # interrupted
                    if self.aux:
                        self.aux.retain()
                    raise
                if self.aux:
                    self.aux.check()
                self.fixture_lock = None

    def run_sessions(self, rows):
        """One pytest session for each image, in the order of the adapter, then the recovery cases in their own.

        The recovery cases install updates and leave the board in the boot that confirmed the last one, where it
        has less stack left (hw_tests/D-60). So nothing else runs after them.
        """
        pending = [row for row in rows if row['verdict'] == 'pending']
        for name, recovery in (('initial', False), ('recovery', True)):
            for mode in self.images:
                group = [row for row in pending if row['image'] == mode and self.board.is_recovery(row['id']) == recovery]
                if not group:
                    continue
                if recovery and self.images[mode].elf_sha == self.active:
                    self.verify(mode)
                else:
                    self.switch(mode)
                self.run_group(mode, group, f'{mode}-{name}')
                self.rerun_failed(mode, group, f'{mode}-recovery-rerun' if recovery else f'{mode}-rerun')

    def rerun_failed(self, mode, group, name):
        """Run each failed case of the group once more."""
        for index, row in enumerate(group, 1):
            if row['verdict'] == 'fail':
                self.verify(mode)
                self.run_group(mode, [row], f'{name}-{index}', rerun=True)

    def begin_build(self, image, text):
        self.phase('build', text, image)

    def prepare_flash(self, port, rows):
        pending = [row for row in rows if row['verdict'] == 'pending']
        self.images.update(self.board.build(self.directory, {row['image'] for row in pending}, self.begin_build,
                                            recovery=any(self.board.is_recovery(row['id']) for row in pending)))
        for name in self.images:
            if needs_ota_candidate([row for row in pending if row['image'] == name]):
                candidate = self.board.build_ota_candidate(self.directory, name, self.begin_build)
                self.ota_pairs[name] = self.check_ota_images(OtaPair(self.images[name], candidate))
        artifacts = self.board.artifacts(self.directory)
        flash = self.board.flash(self.inventory.main, self.device, port, self.directory, artifacts,
                                 self.directory / 'flash.log', self.lock, images=tuple(self.images))
        return flash, artifacts

    def check_ota_images(self, pair):
        a, b = pair.baseline, pair.candidate
        if {a.project, b.project} != {self.board.project} or a.elf_sha == b.elf_sha or a.version == b.version:
            raise ValueError('OTA requires the built normal baseline and a distinct production candidate')
        return pair

    def expect_pair(self, pair):
        """Record the images that the session about to start may leave on the board (hw_tests/D-83)."""
        found = pair.to_record() if pair else None
        if self.recovery.get('ota_pair') != found:
            self.recovery['ota_pair'] = found
            write_json(self.guard, self.recovery)

    def switch(self, mode):
        image = self.images[mode]
        flashed = image.elf_sha != self.active
        if flashed:
            self.phase('flash', f'{mode}: flashing confirmed app slot', mode)
            # A failed flash leaves the active app unknown until it is read back.
            self.active = None
            self.slot = self.flash.write(self.slot, image)
        else:
            self.note(f'{mode}: ELF already matches')
            if self.board.reboot_before_tests:
                self.reboot('it may still be in the boot that confirmed this image')
        self.verify(mode)
        self.active = image.elf_sha
        entry = dict(mode=mode, elf_sha=image.elf_sha, version=image.version, flashed=flashed, slot=self.slot)
        if flashed and self.flash.used:
            entry['via'] = self.flash.used
        self.report['boards']['main']['images'].append(entry)

    def reboot(self, reason):
        """Start an ordinary boot: one that confirmed an OTA update has less stack left (hw_tests/D-60)."""
        self.note(f'Rebooting the board: {reason}')
        self.device.reboot(save=False)

    def verify(self, mode):
        if mode == 'hil-app':
            serial_port, _ = open_ready(self.flash.port)
            serial_port.close()
        else:
            _, _, ota = checked_board(self.device, self.inventory.main.device_id, self.kind)
            if ota['running_slot'] != self.slot or ota['elf_sha256'] != self.images[mode].elf_sha:
                raise RuntimeError(f'{mode}: unexpected active firmware or OTA slot')
            verify_snapshot(self.device, self.snapshot)

    def confirmed_still(self):
        return self.confirmation is not None and still_confirmed(self.confirmation, self.inventory.path)

    def run_group(self, mode, rows, name, *, rerun=False):
        self.phase('rerun' if rerun else 'test', f'{name}: {len(rows)} selected', mode)
        wired = any(row['id'] in self.wired for row in rows)
        if wired and not self.confirmed_still():
            raise RuntimeError(f'{name}: the confirmation of harness {self.confirmation.harness!r} was taken back, or its '
                               'wiring changed, after this run began')
        batch = self.directory / name
        batch.mkdir()
        # `generic` runs normal-image cases: pytest sees the normal image, built on generic.
        marker, firmware = ('normal' if mode == GENERIC else mode), self.board.images[mode].firmware
        argv = [*PYTEST, '-s', '--target', 'bench', '--image', marker, '--inventory', str(self.inventory.path),
                '--inventory-sha', self.inventory.sha256, '--run-snapshot', str(self.directory / 'snapshot.json'),
                '--image-sha', self.images[mode].elf_sha, '--image-slot', str(self.slot),
                '--lock-held', '--lock-path', str(self.lock.path), '--cli', str(self.cli),
                '--evidence', str(batch), '--junitxml', str(batch / 'junit.xml'),
                '--runner-events', str(batch / 'events.jsonl'),
                '--board', self.inventory.main.name]
        if firmware:
            argv += ['--firmware', firmware]
        for probe, path in self.probes.items():
            argv += [f'--probe-{probe}', str(path)]
        recovery_group = any(self.board.is_recovery(row['id']) for row in rows)
        if recovery_group:
            argv += ['--h723-images', str(self.directory)]
        if wired:
            argv += ['--confirmation', str(self.directory / CONFIRMATION)]
        if self.aux:
            argv += ['--pair', self.target]
        if self.args.attended:
            argv.append('--attended')
        if self.args.long:
            argv.append('--long')
        pair = self.ota_pairs[mode] if needs_ota_candidate(rows) else None
        if pair:
            argv += ['--ota-baseline', str(pair.baseline.path), '--ota-candidate', str(pair.candidate.path)]
        argv += [str(HIL / row['id']) for row in rows]
        self.expect_pair(pair)
        self.flash.mark(True)  # tests change the layout and may reboot the board
        env = {**host_env(), OWNER_ENV: self.lock.info.token, self.board.lock_env: str(self.lock.path),
               'DRIVELINK_HIL_CLI_LOG': str(batch / 'cli.jsonl'),
               'DRIVELINK_HIL_LAYOUT_RECOVERY': str(batch / 'layout-recovery.json'),
               'DRIVELINK_HIL_STACK_BASELINE': str(self.stack_file)}
        if self.aux:
            env[self.aux.adapter.lock_env] = str(self.aux.lock.path)
        if self.fixture_lock is not None:
            env[FIXTURE_LOCK_ENV] = str(self.fixture_lock.path)
            env[FIXTURE_OWNER_ENV] = self.fixture_lock.info.token
        timeout = RECOVERY_SESSION_TIMEOUT_S if recovery_group else SESSION_TIMEOUT_S
        session = Session(self.events, self.target, self.directory, batch, rows)
        try:
            code = invoke(argv, batch / 'pytest.log', timeout=timeout, env=env,
                          link=session.link(RECOVERY_GRACE_S if recovery_group else GRACE_S))
            stopped = self.events.stopped
            if not stopped and not all((batch / file).is_file() for file in ('session.json', 'junit.xml')):
                raise RuntimeError(f'{name}: pytest infrastructure failed (exit {code}); see {batch}')
        except BaseException as exc:
            # What the cases did before a crash, a timeout or Ctrl+C still counts.
            cut_off = (('stopped', 'the run was interrupted') if isinstance(exc, KeyboardInterrupt)
                       else ('error', 'its pytest session failed'))
            self.add_attempts(mode, rows, session.attempts_so_far(*cut_off))
            raise
        if stopped:
            self.at['case'] = session.running
        self.add_attempts(mode, rows, session.attempts_so_far() if stopped else session.attempts())
        verdicts = {row['verdict'] for row in rows}
        if 'error' in verdicts or not stopped and (code not in (0, 1) or session.guard_errors or 'pending' in verdicts):
            raise RuntimeError(f'{name}: setup, cleanup or evidence failed; see {batch}')
        if stopped and any(row['id'] not in session.ended for row in rows):
            raise Stopped(stopped)

    def add_attempts(self, mode, rows, attempts):
        for row in rows:
            if row['id'] in attempts:
                self.add_attempt(mode, row, attempts[row['id']])

    def add_attempt(self, mode, row, attempt):
        row['attempts'].append(attempt)
        row['evidence'].extend(attempt['evidence'])
        outcome = attempt['verdict']
        if outcome == 'stopped' and len(row['attempts']) == 2:
            return  # it failed before, and that stands
        row['rerun'] = len(row['attempts']) == 2
        row['verdict'] = 'pass-after-rerun' if outcome == 'pass' and row['rerun'] else outcome
        if row['rerun'] and outcome == 'deferred':
            row['verdict'] = 'fail'
        row['reasons'].extend(attempt['reasons'])
        row['duration_s'] += attempt['duration_s']
        row['metrics'] = attempt['metrics']
        if 'stacks' in attempt['metrics']:
            minimum = self.report['stacks'].setdefault('main', {}).setdefault(mode, {})
            for task, free in attempt['metrics']['stacks'].items():
                minimum[task] = min(minimum.get(task, free), free)

    def restore(self):
        restore = self.report['restore']
        restore.update(attempted=True, image='normal', image_verified=False, layout_verified=False,
                       disarmed=False, bench_refused=False)
        try:
            self.phase('restore', 'Restoring normal firmware and verifying the saved board state', 'normal')
            pair = recorded_pair(self.recovery, self.directory, self.board)
            wait_for_ota_boot(self.device, self.board, pair)
            self.dump_silent_board()
            # Only a run that holds the fixture for recovery cases may pulse NRST, while its harness is still confirmed.
            reset = (self.fixture_lock is not None
                     and any(self.board.is_recovery(row['id']) and row['verdict'] != 'deferred'
                             for row in self.report['tests']))
            if self.board.reach_for_restore(self.flash, self.inventory, self.lock, self.directory / 'flash.log',
                                            mutated=self.recovery.get('mutated', True), reset=reset,
                                            may_pulse=self.confirmed_still, note=self.fixture_failed):
                self.note(RESET_NOTE)
            restore_board(self.device, self.flash, self.slot, self.images['normal'], self.snapshot, restore,
                          recovery_root=self.directory, kind=self.kind, pair=pair)
        except Exception as exc:
            self.error(exc)
            if not self.recovery.get('mutated', True) and self.unchanged():
                return
            self.retain()
        except BaseException:
            self.error('restore interrupted')
            self.retain()
            raise
        else:
            self.guard.unlink()

    def fixture_failed(self, message):
        """The restore goes on without the fixture, so a run can still pass: keep the reason in the report."""
        self.report['restore']['fixture_error'] = message
        self.note(message)

    def dump_silent_board(self):
        """Read a board that stopped answering over ST-Link before the restore resets it (hw_tests/D-24)."""
        if not self.board.has_swd:
            return
        try:
            self.device.connect(timeout=6)
            return
        except AssertionError as exc:
            if not getattr(exc, 'no_reply', False):
                return  # it answered, or another program has its port: the restore will name it
        name = 'swd-dump.json'
        dump = self.board.dump(self.inventory.path, self.directory / name, 'hil.py dump', self.note)
        if dump:
            self.report['dump'] = dict(file=name, summary=summarize(dump))

    def unchanged(self):
        """Clear the record when nothing changed the board and it still matches preflight."""
        try:
            board_unchanged(self.device, self.snapshot, self.slot, self.recovery['original_sha'], self.kind)
        except Exception as exc:
            self.error(f'unchanged-board check failed: {exc}')
            return False
        self.report['restore']['unchanged_verified'] = True
        self.guard.unlink()
        self.note('No write or test changed the board; it still matches preflight. Recovery record cleared.')
        return True

    def retain(self):
        restore = self.report['restore']
        restore['recovery'] = self.recovery['command']
        self.note(f"Recovery record retained at {self.guard}. Run {restore['recovery']}")


def repair_test_layout(device, recovery_root, device_id):
    if recovery_root is None:
        return False
    records = sorted([*recovery_root.glob('*/layout-recovery.json'),
                      *recovery_root.glob('*/*/aux_recovery.json')])
    if not records:
        return False
    if len(records) != 1:
        raise RuntimeError('multiple test layout recovery records remain; reconcile them before recovery')
    saved = Snapshot.from_json(read_json(records[0]))
    if saved.device_id != device_id:
        raise RuntimeError(f'test recovery record has the wrong device ID: {records[0]}')
    restore(device, saved, allow_safe_mode=True, abort_capture=True)
    records[0].rename(records[0].with_suffix('.restored.json'))
    return True


def restore_board(device, flash, slot, normal, snapshot, result, *, recovery_root=None, kind=DEFAULT_KIND,
                  pair=None):
    """Return the board to `normal` in `slot`, with the layout of `snapshot`, and verify all of it.

    `pair` holds the images that an OTA case may have left, None when the last session had none.
    """
    logical = adapter(kind).logical_slot
    try:
        # An OTA case that was cut off may have left the H723's loader copying an image.
        info = device.connect(timeout=REBOOT_TIMEOUT_S if pair else 6)
    except AssertionError:
        info = None
    if info:
        check_identity(info, snapshot.device_id, kind)
    ota = device('ota-status') if info else None
    if ota and logical and not ota['pending_confirm'] and ota['running_slot'] == ota['boot_slot']:
        # The H723's slot is only the journal's generation bit (multi_controller/D-140): an install
        # that a power cut or a lost host left for the loader to finish may have
        # flipped it. An upload the loader never committed is released first.
        slot = ota['running_slot']
        if ota['state'] != 0:
            device('ota-abort')
            ota = device('ota-status')
    if ota and pair and not is_home(ota, ota['elf_sha256'], slot):
        # The run was cut off in its OTA case, which left another state, slot or image (hw_tests/D-67). On the
        # S3 the way back ends in `slot`, and on the H723 the images alone tell (multi_controller/D-140).
        bring_back(device, pair.baseline.path, pair.baseline.elf_sha, pair.candidate.elf_sha, None if logical else slot)
        ota = device('ota-status')
        slot = ota['running_slot'] if logical else slot
    if ota and not is_home(ota, ota['elf_sha256'], slot):
        raise RuntimeError('OTA state or active slot changed; inspect it before recovery')
    if not ota or ota['elf_sha256'] != normal.elf_sha:
        if info and device('status')['arm_state'] != 0:
            # DISARM is always accepted. A latched fault (2) is disarmed, and
            # the reboot after the flash clears the latch.
            try:
                device('disarm')
                wait_until(lambda: device('status')['arm_state'] in (0, 2), 'disarmed or faulted state', timeout=3)
            except AssertionError:
                if (not repair_test_layout(device, recovery_root, snapshot.device_id)
                        or device('status')['arm_state'] not in (0, 2)):
                    raise RuntimeError('device is not disarmed; resolve its state before flashing') from None
        written = flash.write(slot, normal)
        slot = slot if written is None else written
    result['slot'] = slot
    info = device.connect()
    check_identity(info, snapshot.device_id, kind)
    ota = device('ota-status')
    if not is_home(ota, normal.elf_sha, slot):
        raise RuntimeError('normal app identity could not be verified')
    result['image_verified'] = True
    repair_test_layout(device, recovery_root, snapshot.device_id)
    checked_board(device, snapshot.device_id, kind)
    result['disarmed'] = True
    verify_snapshot(device, snapshot)
    result['layout_verified'] = True
    refusal = device('bench-crash', code=5)
    if (refusal.get('result'), refusal.get('detail')) != (1, 9):
        raise RuntimeError(f'normal firmware did not explicitly refuse bench-crash: {refusal}')
    result['bench_refused'] = True


def overall(report):
    values = {row['verdict'] for row in report['tests']}
    if report['errors'] or 'error' in values:
        return 'error'
    if 'fail' in values:
        return 'fail'
    if report['run'].get('stopped'):
        return 'stopped'
    if 'pass-after-rerun' in values:
        return 'pass-after-rerun'
    if 'pass' in values:
        return 'pass'
    return 'pending' if 'pending' in values else 'deferred'


def summary(report):
    counts = Counter(row['verdict'] for row in report['tests'])
    reruns = sum(1 for row in report['tests'] if row.get('rerun'))
    text = ', '.join(f'{number} {name}' for name, number in sorted(counts.items())) or 'no cases'
    return text + (f'; {reruns} rerun' + ('s' if reruns != 1 else '') if reruns else '')


def reruns_cmd(args):
    """List the cases of a target that failed or were rerun, the most reruns first."""
    target = selected_target(args)
    kept = {key: case.counts for key, case in history.load(kept_runs(target, args.lock_path), target).items()}
    unstable = {key: counts for key, counts in kept.items() if counts['failed'] or counts['reruns']}
    for key, counts in sorted((kept if args.all else unstable).items(),
                              key=lambda item: (-item[1]['reruns'], -item[1]['failed'], item[0])):
        print(history.counts_line(*key, counts))
    print(f'{len(unstable)} of {len(kept)} {target_name(target)} cases failed or needed a rerun in the kept runs')
    return 0


def print_groups():
    print('Name the groups to run, or pass --ids FILE, --failed or --changed [BASE]. The groups are:')
    for name, text in {**GROUPS, EVERYTHING: listing.EVERYTHING_TEXT}.items():
        print(f'  {name:<11}{text}')


def run_targets(args):
    """The targets that a run drives. `all` leaves out, and names, each with a board that isn't connected."""
    if args.target != ALL:
        return [selected_target(args)]
    path, found = workspace.inventory_path(args.inventory), []
    listed = {entry.kind: entry for entry in list_boards(path)}
    for kind, board in ADAPTERS.items():
        if kind not in listed:
            say(f'{board.target}: not in {path}, skipped')
        elif connected_port(listed[kind].port.resolve) is None:
            say(f'{board.target}: not connected, skipped')
        else:
            found.append(kind)
    for name, pair in PAIRS.items() if args.changed is None else ():
        if pair.main not in found:
            continue  # said above
        if pair.aux not in listed:
            say(f'{name}: no {pair.aux} in {path}, skipped')
        elif connected_port(listed[pair.aux].port.resolve) is None:
            say(f'{name}: the {pair.aux} is not connected, skipped')
        else:
            found.append(name)
    return found


def say(message):
    print(message, flush=True)


def select(args, targets, tell=say, reports=None):
    """Yield (Selection, cases, what to put into the report) for each target that has something to run.

    `tell` gets what a person should know: what --changed found, and why a target has nothing. With `reports`,
    a dict, what --changed found goes there by target instead.
    """
    cases = functools.cache(collected_cases)
    ids = read_ids(args.ids, TARGETS if args.target == ALL else targets, cases(None)) if args.ids else {}
    for target in targets:
        asked = dict(ids=None, failed=args.failed, changed=None)
        if args.changed is not None:
            changed = select_changed(args.changed, cases(None), worktree=args.worktree, kind=target)
            selection, asked['changed'] = changed.selection, changed.to_dict()
            if reports is None:
                for line in changed.lines():
                    tell(line)
            else:
                reports[target_name(target)] = changed
            if selection is None:
                continue
            selection = replace(selection, only=args.only)
        elif args.ids:
            selection = Selection(target, only=args.only, ids=ids[target])
            asked['ids'] = sorted(f'{node}@{image}' for node, image in ids[target])
        else:
            selection = by_groups(target, args.groups, only=args.only,
                                  generic=args.generic and GENERIC in adapter(main_kind(target)).images)
            if args.failed:
                selection = failed_last(args, selection, cases(None), tell)
        found = cases(selection.only)
        if not selection.pick(found):
            tell(f'{target_name(target)}: no case matches this selection')
            continue
        yield selection, found, asked


def failed_last(args, selection, cases, tell):
    """Narrow the selection to the cases whose last kept result is a failure or an error."""
    kept = history.load(kept_runs(selection.target, args.lock_path), selection.target)
    known = {(case['nodeid'], image) for case in cases for image in images_of(case, selection.target)}
    failed = {key for key, case in kept.items() if case.last is not None and case.last.failed}
    for node, image in sorted(failed - known):
        tell(f'{target_name(selection.target)}: {node}@{image} failed last, but no case has that ID now')
    return replace(selection, ids=frozenset(failed & known), full=True)


def filtered(args):
    return bool(args.groups or args.ids or args.failed or args.changed is not None or args.only)


def list_cmd(args):
    """Print the groups of each target, or the cases of a selection, with when they last passed."""
    if args.target not in (None, ALL):
        names = [selected_target(args)]
    else:
        names = TARGETS if args.changed is None else list(ADAPTERS)
    commits, notes, targets, changed = listing.Commits(), [], [], {}

    def add(target, cases, pairs=None):
        kept = history.load(kept_runs(target, args.lock_path), target)
        entry = listing.target_entry(target, cases, kept, commits, pairs)
        if entry['cases']:
            targets.append(entry)
        elif args.target not in (None, ALL):
            notes.append(f'{target_name(target)}: no case runs on it yet')

    if filtered(args):
        for selection, cases, _ in select(args, names, notes.append, changed):
            add(selection.target, cases, selection.pick(cases))
    else:
        cases = collected_cases()
        for target in names:
            add(target, cases)
    other = [] if filtered(args) or args.target not in (None, ALL) else listing.other_checks()
    due = None if filtered(args) else full_bench_status(notes)
    if args.json:
        print(json.dumps(dict(version=listing.VERSION, head=output(['git', 'rev-parse', 'HEAD']), targets=targets,
                              changed={name: found.to_dict() for name, found in changed.items()}, other=other,
                              full_bench=due and due.to_dict(), notes=notes), indent=2))
        return 0
    for note in notes:
        print(note)
    for found in changed.values():
        print('\n'.join(found.lines()))
    for entry in targets:
        print('\n'.join(listing.case_lines(entry) if filtered(args) else [*listing.group_lines(entry), '']))
    if other:
        print('\n'.join(listing.other_lines(other)))
    if due:
        print(due.text)
    return 0


def full_bench_status(notes):
    """Whether a full bench run on main is due, or None with a note: the list is worth having without it."""
    try:
        return full_bench.status(datetime.datetime.now(datetime.timezone.utc).date())
    except (OSError, RuntimeError) as exc:
        notes.append(f'whether a full bench run is due is not known: {exc}')
        return None


def run(args):
    if not (args.groups or args.ids or args.failed or args.changed is not None):
        print_groups()
        return EXIT['deferred']
    person = not args.attended or person_present(args)
    code = EXIT['error']
    with event_stream(args.events, args.client) as events:
        try:
            if not person:
                raise ValueError('--attended needs a person: start the run at a terminal, or from the DriveLink extension '
                                 'of VS Code. Nothing was started')
            code = run_selected(args, events)
        except ERRORS as exc:
            if not args.events:
                raise
            events.error(exc)
        except Exception as exc:  # a bug: the client gets the same end, and stderr the traceback
            if not args.events:
                raise
            events.error(f'{type(exc).__name__}: {exc}')
            traceback.print_exc()
        finally:
            events.emit('end', code=code)
    return code


def person_present(args):
    """Whether a person can answer: at this terminal, or in the dialogs of the extension (hw_tests/D-49).

    The name of a client proves nothing. It keeps an agent or a script from starting such a run by accident.
    """
    if args.events:
        return args.client == wiring.VSCODE
    return at_terminal()


def at_terminal():
    return is_terminal(sys.stdin) and is_terminal(sys.stdout)


def is_terminal(stream):
    if not stream.isatty():
        return False
    if os.name != 'nt':
        return True
    import ctypes
    import msvcrt

    # NUL is a character device too, so isatty() is true for it. It has no console mode.
    handle = ctypes.c_void_p(msvcrt.get_osfhandle(stream.fileno()))
    return bool(ctypes.windll.kernel32.GetConsoleMode(handle, ctypes.byref(ctypes.c_uint32())))


def run_selected(args, events):
    targets = run_targets(args)
    if args.generic and not any(GENERIC in adapter(main_kind(target)).images for target in targets):
        raise ValueError(f'the {GENERIC} image is ESP32-S3 only')
    chosen = list(select(args, targets, events.note))
    if not chosen:
        # No run folder, no report, no hardware-log row.
        return EXIT['pass'] if targets and (args.failed or args.changed is not None) else EXIT['deferred']
    held = wiring.RunWiring()
    ask_wiring(args, chosen, held, events)
    if events.stopped:
        events.note('Nothing was started.')
        return EXIT['stopped']
    plan = make_plan(args, chosen, held)
    events.emit('plan', **plan)
    if not start_long_run(args, plan, events):
        events.note('Nothing was started.')
        return EXIT['stopped']
    codes = []
    for selection, cases, asked in chosen:
        if events.stopped:
            events.note(f'{target_name(selection.target)}: not started, {events.stopped}')
            codes.append(EXIT['stopped'])
            break
        report = run_board(args, selection, cases, asked, events, held)
        codes.append(EXIT[report['verdict']])
        if INTERRUPTED in report['errors']:
            break  # Ctrl+C ends the whole run, not only this target's part
    return max(codes, key=WORST.index)


def ask_wiring(args, chosen, held, events):
    """Ask whoever started the run to confirm each harness whose wired cases would start (hw_tests/D-40). An agent and a
    script aren't asked: their runs start the rest."""
    if not person_present(args):
        return
    for selection, cases, _ in chosen:
        inventory = inventory_of(main_kind(selection.target), args.inventory)
        ports = available_ports(inventory, selection.target)
        if (any(is_wired(case) and not not_run_reasons(case, image, inventory, ports, target=selection.target, confirmed=True,
                                                       attended=args.attended, full=selection.full)
                for case, image in selection.pick(cases)) and held.current(inventory) is None):
            held.ask(inventory, events, wiring.VSCODE if args.events else 'terminal')
        if events.stopped:
            return


def make_plan(args, chosen, held):
    """What a run is about to do, for its client. Looks up the ports, and opens none."""
    boards, rows, seconds, untimed = [], [], 0, 0
    for selection, cases, _ in chosen:
        target, kind = selection.target, main_kind(selection.target)
        inventory = inventory_of(kind, args.inventory)
        ports = available_ports(inventory, target)
        kept, start = history.load(kept_runs(target, args.lock_path), target), []
        confirmed = held.current(inventory) is not None
        for case, image in selection.pick(cases):
            reasons = not_run_reasons(case, image, inventory, ports, target=target, confirmed=confirmed,
                                      attended=args.attended, full=selection.full)
            rows.append(dict(id=case_id(target, case['nodeid'], image), group=case['group'], wired=is_wired(case),
                             attended=case['attended'], reasons=reasons,
                             expected_s=kept.get((case['nodeid'], image), listing.NEVER).typical_s))
            if not reasons:
                start.append((case, image))
        more, unknown = listing.expected(target, start, kept)
        seconds, untimed = seconds + more, untimed + unknown
        boards.append(dict(target=target_name(target), kind=kind, name=inventory.main.name, port=ports['main']))
        if target in PAIRS and (aux := inventory.aux_of(PAIRS[target].aux)):
            boards.append(dict(target=target, kind=aux.kind, name=aux.name, port=ports['aux']))
    return dict(boards=boards, cases=rows, expected_s=seconds, untimed=untimed)


def start_long_run(args, plan, events):
    """Ask the client before an unwired run that takes long (hw_tests/D-39). A terminal run just starts."""
    if (not args.events or plan['expected_s'] + UNTIMED_S * plan['untimed'] <= LONG_RUN_S
            or any(case['wired'] and not case['reasons'] for case in plan['cases'])):
        return True
    untimed = f" plus {plan['untimed']} cases without a known time" if plan['untimed'] else ''
    choice, _ = events.ask(LONG_RUN, f"This run takes about {listing.duration(plan['expected_s'])}{untimed}. Start it?",
                           ('start', 'skip'))
    return choice == 'start'


def run_board(args, selection, cases, asked, events, held):
    """Run one target under the lock of its main and return the report."""
    kind = main_kind(selection.target)
    lock = BenchLock(board_lock_path(kind, args.lock_path))
    asked = dict(target=target_name(selection.target), board_kind=kind, groups=list(args.groups),
                 filters=dict(only=args.only, generic=args.generic, long=args.long, **asked), attended=args.attended,
                 client=args.client)
    with ExitStack() as stack:
        try:
            stack.enter_context(lock)
        except (BenchLockError, OSError) as exc:
            return run_with_report(args, asked, selection, cases, lock, events, held, lock_error=exc)
        return run_with_report(args, asked, selection, cases, lock, events, held)


def run_with_report(args, asked, selection, cases, lock, events, held, *, lock_error=None):
    directory, report = begin_report(asked, lock.path.parent)
    runner = Run(args, directory, report, selection, cases, events, held)
    write_json(directory / 'report.json', report)
    try:
        if lock_error is not None:
            raise lock_error
        runner.execute(lock)
    except Stopped as exc:
        report['run']['stopped'] = dict(reason=str(exc), time=timestamp().isoformat(), **runner.at)
        runner.note(f"Stopped in {report['run']['stopped']['phase']}: {exc}")
    except (Exception, KeyboardInterrupt, SystemExit) as exc:
        runner.error(INTERRUPTED if isinstance(exc, KeyboardInterrupt) else exc)
    finally:
        target = report['run']['target']
        report['questions'] = [asked for asked in events.questions
                               if asked['case'] is None or asked['case'].startswith(f'{target} ')]
        report['run']['ended'] = timestamp().isoformat()
        report['verdict'] = overall(report)
        report['artifacts'] = sorted(path.relative_to(directory).as_posix()
                                     for path in directory.rglob('*') if path.is_file()
                                     and path.name != 'report.json')
        write_json(directory / 'report.json', report)
        history.add_counts(report, directory.parent, selection.target)  # reads the report just written
        write_json(directory / 'report.json', report)
        for row in report['tests']:
            if 'history' in row:
                events.note('Kept runs of ' + history.counts_line(row['id'], row['image'], row['history']))
        events.note(f"{report['verdict']} ({summary(report)}): {directory / 'report.json'}")
        events.emit('run-end', target=target, verdict=report['verdict'], report=str(directory / 'report.json'),
                    restored=restored(report['restore']), stopped=report['run']['stopped'])
    return report


def restored(restore):
    """Whether the main is back as preflight found it and the aux runs the image of the run, or None if the run never
    touched them."""
    if not restore['attempted']:
        return None
    return bool((restore['bench_refused'] or restore.get('unchanged_verified')) and restore.get('aux_verified', True))


def retain_cli(cli, directory):
    """Copy the host CLI into the run folder so recovery uses the same binary."""
    retained = directory / 'host-cli' / Path(cli).name
    retained.parent.mkdir(exist_ok=True)
    shutil.copyfile(cli, retained)
    shutil.copymode(cli, retained)
    return retained


def recorded_cli(record):
    """Return the CLI a recovery record names, refusing one that changed since the run."""
    cli = Path(record['cli'])
    if 'cli_sha256' in record and (not cli.is_file() or file_sha(cli) != record['cli_sha256']):
        raise ValueError(f'recovery CLI {cli} is missing or differs from the run; restore the retained run folder')
    return cli


def run_directory(arg, lock_path=None):
    path = Path(arg)
    if not path.is_absolute() and len(path.parts) == 1:
        path = runs_root(lock_path) / path
    return path.resolve()


def recover(args):
    """Restore each board whose last run left a recovery record, or only TARGET. One that fails keeps its record.

    The mains come first: the aux of a run isn't written while its main is still pending.
    """
    every = args.target in (None, ALL)
    names = [*ADAPTERS, *AUXES] if every else [args.target if args.target in AUXES else selected_kind(args)]
    pending = [kind for kind in names if recovery_path(board_lock_path(kind, args.lock_path), kind).exists()]
    names = {kind: kind if kind in AUXES else adapter(kind).target for kind in names}
    if not pending:
        print(f"{', '.join(names.values())}: no recovery is pending")
    code = 0
    for kind in pending:
        try:
            done = pairs.recover(kind, args.lock_path) if kind in AUXES else recover_board(kind, args.lock_path)
            print(f'{names[kind]}: {done}')
        except ERRORS as exc:
            print(f'ERROR {names[kind]}: {exc}', file=sys.stderr)
            code = 3
    return code


def recover_board(kind, lock_path):
    """Restore the board from the record that its run left, and say what was verified."""
    board = adapter(kind)
    with BenchLock(board_lock_path(kind, lock_path)) as lock:
        guard = recovery_path(lock.path, kind)
        record = read_json(guard)
        directory = Path(record['run'])
        if not directory.is_dir():
            raise ValueError(f'the run folder {directory} is gone, and the recovery record at {guard} needs its firmware '
                             'and snapshot; put the folder back')
        wait_for_child(directory)
        inventory = load_inventory(record['inventory'], record.get('board'))
        if (inventory.sha256 != record['inventory_sha'] or inventory.unattended_pin_reasons(())
                or inventory.main.kind != kind or record.get('kind', DEFAULT_KIND) != kind):
            raise ValueError('recovery requires the unchanged, unloaded inventory')
        port = inventory.main.protocol.resolve() if board.keeps_port else None
        cli = device_for(inventory.main, recorded_cli(record), port, directory / 'recovery-cli.jsonl')
        snapshot = Snapshot.from_json(read_json(directory / 'snapshot.json'))
        normal_file = directory / 'normal.bin'
        flash_log = directory / 'recovery-flash.log'
        board.check_artifacts(directory, record)
        normal = board.read_image(normal_file)
        flash = board.flash(inventory.main, cli, port, directory, record, flash_log, lock)
        pair = recorded_pair(record, directory, board)
        wait_for_ota_boot(cli, board, pair)
        if board.reach_for_restore(flash, inventory, lock, flash_log, mutated=record.get('mutated', True), reset=True,
                                   may_pulse=lambda: wiring.may_reset(inventory, at_terminal())):
            print(RESET_NOTE)
        if (normal.elf_sha != record['normal_sha'] or snapshot.device_id != record['device_id']
                or snapshot.device_id != inventory.main.device_id):
            raise ValueError('recovery artifacts do not match the saved board or firmware')
        flash = GuardedFlash(flash, guard, record)
        restore = {}
        try:
            try:
                restore_board(cli, flash, record['slot'], normal, snapshot, restore, recovery_root=directory, kind=kind,
                              pair=pair)
            except bench_fw.H723Unreachable as exc:
                if not record.get('mutated', True):
                    raise
                print(exc)
                rescue = board.rescue(record, guard, cli, directory, flash_log)
                restore = {'rescue': rescue}
                restore_board(cli, flash, record['slot'], normal, snapshot, restore, recovery_root=directory, kind=kind,
                              pair=pair)
            message = 'Verified normal image, saved layout, disarm, and bench command refusal.'
        except Exception as exc:
            # Records from before the flag existed count as changed.
            if record.get('mutated', True) or 'original_sha' not in record:
                raise
            board_unchanged(cli, snapshot, record['slot'], record['original_sha'], kind)
            restore.update(unchanged_verified=True, restore_error=str(exc))
            message = ('Normal firmware was not restored, but no write or test changed the board and it '
                       'still matches preflight.')
        write_json(directory / 'recovery-result.json', restore)
        guard.unlink()
    return message


def read_report(directory):
    report = read_json(directory / 'report.json')
    if report['schema'] != 2:
        raise ValueError(f"{directory.name} has report schema {report['schema']}; review and log read schema 2 only")
    if (report['verdict'] not in EXIT or report['verdict'] != overall(report)
            or report['run']['id'] != directory.name or not report['run']['ended']):
        raise ValueError('invalid run report schema, identity, or verdict')
    root = directory.resolve()  # an 8.3 or linked folder name resolves to its long form
    for name in set(report['artifacts']).union(*(row['evidence'] for row in report['tests'])):
        path = (directory / name).resolve()
        if not path.is_relative_to(root) or not path.is_file():
            raise ValueError(f'invalid evidence path: {name}')
    restore = report['restore']
    if report['verdict'] in ('pass', 'pass-after-rerun') and (
            not all(restore.get(key) is True for key in ('attempted', 'image_verified', 'layout_verified',
                                                        'disarmed', 'bench_refused'))
            or restore.get('image') != 'normal'):
        raise ValueError('passing report lacks verified normal restoration')
    if report['verdict'] in ('pass', 'pass-after-rerun') and 'aux' in report['boards'] and restore.get('aux_verified') is not True:
        raise ValueError('passing report lacks the verified image of the aux')
    return report


def review(args):
    directory = run_directory(args.run, args.lock_path)
    report = read_report(directory)
    print(f"Evidence verified for {report['run']['id']} ({report['verdict']})")
    return EXIT[report['verdict']]


def asked_for(run):
    """What a run was asked for, in a few words: its target, then the groups or the filter."""
    filters = run['filters']
    words = [run['target'], *run['groups']]
    if filters['ids']:
        words.append(f"{len(filters['ids'])} cases by ID")
    if filters['failed']:
        words.append('failed last')
    if filters['changed']:
        words.append(f"changed since {filters['changed']['base']}")
    if filters['only']:
        words.append(f"-k {filters['only']}")
    if filters.get('long'):  # reports from before it have no such field
        words.append('--long')
    return ' '.join(words) + (' + generic' if filters['generic'] else '')


def draft_log(report, directory, note=''):
    run, board = report['run'], report['boards'].get('main', {})
    counts = Counter(row['verdict'] for row in report['tests'])
    imgs = ', '.join(f"{row['mode']} {row['elf_sha'][:16]}" for row in board.get('images', []))
    steps = ', '.join(f'{number} {name}' for name, number in sorted(counts.items()))
    aux = report['boards'].get('aux')
    if aux:
        imgs += ''.join(f", {aux['kind']} {row['mode']} {row['elf_sha'][:16]}" for row in aux['images'])
    lowest = [free for tasks in report['stacks'].get('main', {}).values() for free in tasks.values()]
    result = f"{report['verdict']} ({steps or 'no cases'})."
    if run.get('stopped'):
        result += f" Stopped in {run['stopped']['phase']}."
    reruns = sum(1 for row in report['tests'] if row.get('rerun'))
    if reruns:
        result += f" {reruns} test{'s' if reruns != 1 else ''} needed a rerun."
    if lowest:
        result += f' Minimum free stack {min(lowest)} B.'
    if report['restore'].get('bench_refused'):
        result += ' Normal image and layout restored.'
    elif report['restore'].get('unchanged_verified'):
        result += ' Board unchanged since preflight; normal image not restored.'
    elif report['restore']['attempted']:
        result += ' Restore unverified.'
    else:
        result += ' No restore attempted.'
    if note:
        result += ' ' + note
    base = directory.parent
    # The default run folder is build/hil in the primary checkout.
    evidence = (directory.relative_to(base.parents[1]).as_posix()
                if base.name == 'hil' and base.parent.name == 'build' else directory.as_posix())
    fields = [run['started'][:10], f'HIL {asked_for(run)}',
              f"{run['id']}, {run['git']['sha'][:7]}, {board.get('device_id', '—')} on {board.get('port') or '—'}"
              + (f', {imgs}' if imgs else ''), f'{result} Evidence: {evidence}/report.json']
    return '| ' + ' | '.join(field.replace('|', r'\|').replace('\n', ' ') for field in fields) + ' |'


def log(args):
    directory = run_directory(args.run, args.lock_path)
    report = read_report(directory)
    row = draft_log(report, directory, args.note)
    if args.write:
        add_log_row(row, report['run']['id'])
    print(row)
    return 0


def add_log_row(row, key):
    """Put a row first in the hardware log, unless a row there already names `key`."""
    original = HARDWARE_LOG.read_text(encoding='utf-8')
    if key in original:
        return
    lines = original.splitlines(keepends=True)
    divider = next(i for i, line in enumerate(lines) if line.startswith('|---'))
    lines.insert(divider + 1, row + '\n')
    HARDWARE_LOG.write_text(''.join(lines), encoding='utf-8')


ARM_STATES = {0: 'disarmed', 1: 'ARMED', 2: 'fault'}
F411_BOOT = re.compile(r'^aux boot (.+)$', re.MULTILINE)


def describe_board(device, expected_id, kind):
    """What a main board says about itself, in short lines. Only reads."""
    info = device.connect(timeout=10)
    check_identity(info, expected_id, kind)
    state, ota = device('status'), device('ota-status')
    instances = device('instances')
    loops = ', '.join(f"{loop['name']} {loop['rate_hz']} Hz" for loop in info['loops'])
    modules = [f"{row['type']}:{row['instance']} {row['label']}" for row in instances if row['type'] != 5]
    flags = [text for bit, text in ((1, 'pending reboot'), (2, 'layout invalid'), (8, 'SAFE MODE')) if info['flags'] & bit]
    if state['flags'] & 8:
        flags.append('unsaved settings')
    if ota['pending_confirm']:
        flags.append('update waits for confirmation')
    return [f"{info['image']} {info['firmware_version']}, build {info['build_id']}, "
            f"protocol v{info['protocol_version']}, slot {ota['running_slot']}",
            ', '.join([ARM_STATES.get(state['arm_state'], f"arm state {state['arm_state']}"), *flags]),
            f'loops: {loops}; ' + ('modules: ' + ', '.join(modules) if modules else 'no modules')]


def describe_f411(port):
    """The F411's boot line, which it sends again when its console opens with DTR."""
    found = F411_BOOT.findall(capture(port, seconds=3, dtr=True))
    return [found[-1].strip()] if found else ['its console sent no boot line']


def describe_entry(entry, port, args):
    """What a connected board reports, read under its lock."""
    if entry.main is None:
        return ['connected; it reports nothing here']
    try:
        with ExitStack() as locks:
            lock_path = board_lock_path(entry.kind)
            locks.enter_context(BenchLock(lock_path))
            if entry.kind == 'f411':
                locks.enter_context(BenchLock(resource_lock_path('aux-peer')))  # aux_hil_bench.py reads its console
                require_recovered(lock_path, entry.kind)
                return describe_f411(port)
            require_recovered(lock_path, entry.kind)
            cli, _ = cli_defaults(args)
            return describe_board(device_for(entry.main, cli, port, None), entry.main.device_id, entry.kind)
    except BenchLockError as exc:
        return [f'busy: {exc}']


def last_passes(kind, lock_path=None):
    """{group: when it last passed} of a main board. A state is worth showing without it."""
    try:
        entry = listing.target_entry(kind, collected_cases(), history.load(kept_runs(kind, lock_path), kind), listing.Commits())
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        return {'not read': str(exc)}
    return {group['name']: listing.passed_text(group) for group in entry['groups'] if group['name'] != EVERYTHING}


def status_all(args):
    """One paragraph per inventory board: what it reports now, when its groups last passed, and its note."""
    for entry in list_boards(workspace.inventory_path(args.inventory)):
        port, lines = None, []
        try:
            port = connected_port(entry.port.resolve)
            lines = describe_entry(entry, port, args) if port else []
        except (OSError, ValueError, RuntimeError, AssertionError, KeyError, SystemExit) as exc:
            port, lines = port or 'not found', [f'not read: {exc}']
        print(f'{entry.name}{"" if entry.kind == entry.name else f" ({entry.kind})"}: {port or "absent"}')
        passes = last_passes(entry.kind) if entry.main and entry.kind in ADAPTERS else {}
        lines += [f'last passed, {name}: {text}' for name, text in passes.items()]
        for line in [*lines, *([f'note: {entry.note}'] if entry.note else [])]:
            print(f'  {line}')
    for state in wiring.states(read_bench(args.inventory)):
        print(f'harness {wiring.state_line(state)}' + (f"\n  note: {state['note']}" if state['note'] else ''))
    return 0


def status(args):
    if args.all:
        return status_all(args)
    kind = selected_kind(args)
    lock = BenchLock(board_lock_path(kind, args.lock_path))
    # aux_hil_bench.py keeps its reports, without a `run`, in the same place.
    runs = ((path, read_json(path).get('run'))
            for path in sorted(lock.path.parent.glob('*/report.json'), reverse=True))
    latest = next((path for path, run in runs if run and run.get('board_kind', DEFAULT_KIND) == kind), None)
    state = {'latest': str(latest) if latest else None, 'board_kind': kind, 'last_passed': last_passes(kind, args.lock_path)}
    owner = read_lock(lock.path)
    state['lock'] = owner.to_dict() if owner else None
    state['recovery_pending'] = recovery_path(lock.path, kind).exists()
    try:
        inventory = inventory_of(kind, args.inventory)
    except (FileNotFoundError, workspace.WorkspaceError) as error:
        state['inventory'] = f'missing: {error}'
        print(json.dumps(state, indent=2))
        return 2
    ports = available_ports(inventory)
    state.update(bench=inventory.name, inventory_sha=inventory.sha256, ports=ports,
                 harnesses=wiring.states(read_bench(inventory.path)))
    try:
        with lock:
            require_recovered(lock.path, kind)
            if ports['main']:
                cli, _ = cli_defaults(args)
                info = device_for(inventory.main, cli, ports['main'], None).connect()
                check_identity(info, inventory.main.device_id, kind)
                state['main'] = info
    except BenchLockError as exc:
        state['lock'] = exc.owner.to_dict() if exc.owner else str(exc)
    except (ValueError, RuntimeError, AssertionError) as exc:
        state['probe'] = str(exc)
    print(json.dumps(state, indent=2))
    return 0


def confirm_cmd(args):
    return wiring.confirm_cmd(args, at_terminal())


def ledger_cmd(args):
    """Print the shared IDs each main lacks, or bring the ledger's counts up to date."""
    cases = collected_cases()
    if args.write:
        print(f'{"wrote" if update(cases) else "unchanged:"} {LEDGER.relative_to(ROOT).as_posix()}')
    ledger = load_ledger()
    print(parity(ledger, ADAPTERS))
    found = problems(ledger, cases, ADAPTERS)
    for line in found:
        print(f'PROBLEM {line}')
    return 1 if found else 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='command', required=True)
    for name in ('run', 'list', 'confirm', 'status', 'lock', 'unlock', 'recover', 'review', 'log', 'reruns', 'ledger'):
        command = sub.add_parser(name)
        if name in ('review', 'log'):
            command.add_argument('run')
        if name == 'run':
            command.add_argument('target', metavar='TARGET', help=f's3, h723, a main of the inventory, a main with an '
                                 f'aux ({", ".join(PAIRS)}), or {ALL} for each of them that is connected, in turn')
            command.add_argument('groups', nargs='*', metavar='GROUP', help='what to run; without one, prints the groups')
        elif name == 'list':
            command.add_argument('target', nargs='?', metavar='TARGET', help='s3, h723, a main of the inventory, or a main with '
                                                                             'an aux (default: every one)')
            command.add_argument('groups', nargs='*', metavar='GROUP', help='list the cases of these groups')
            command.add_argument('--json', action='store_true')
        elif name == 'recover':
            command.add_argument('target', nargs='?', metavar='TARGET', help=f's3, h723, a main of the inventory or {", ".join(AUXES)} '
                                                                             '(default: every board with a pending recovery)')
        elif name in ('status', 'lock', 'unlock', 'reruns'):
            command.add_argument('target', nargs='?', metavar='TARGET', help='s3 (default), h723 or a main of the inventory')
        elif name == 'confirm':
            command.add_argument('name', nargs='?', metavar='NAME',
                                 help='a harness of the bench file (default: list each harness and its state)')
            command.add_argument('--by-agent', action='store_true', help='store the yes that the user gave an agent in chat')
            command.add_argument('--client', choices=(wiring.VSCODE,), help='store the yes of a dialog of the VS Code extension')
            command.add_argument('--withdraw', action='store_true',
                                 help='take the confirmation back, also while a run uses it')
            command.add_argument('--json', action='store_true', help='print what a dialog shows; stores nothing')
        if name in ('run', 'list', 'confirm', 'status', 'lock', 'unlock', 'recover', 'reruns'):
            command.add_argument('--inventory', type=Path, help='inventory override (default: configured bench)')
        if name in ('run', 'status'):
            command.add_argument('--cli', type=Path)
        if name == 'status':
            command.add_argument('--all', action='store_true',
                                 help='every board: the firmware, layout and arm state it reports, and its inventory note')
        if name == 'reruns':
            command.add_argument('--all', action='store_true', help='also the cases that never failed')
        if name not in ('confirm', 'ledger'):
            command.add_argument('--lock-path', type=Path, help='absolute shared lock; run folders sit beside it')
        if name in ('run', 'list'):
            command.add_argument('--ids', type=Path, metavar='FILE',
                                 help='the cases of a file, one ID on each line: TARGET NODE[@IMAGE]')
            command.add_argument('--failed', action='store_true', help='the cases whose last kept result is a failure')
            command.add_argument('--changed', nargs='?', const='origin/main', metavar='BASE',
                                 help='the cases that the changes since BASE (default origin/main) need')
            command.add_argument('--worktree', action='store_true',
                                 help='with --changed, include uncommitted working-tree changes')
            command.add_argument('--only', metavar='EXPR', help='of the selected cases, those that match this pytest -k '
                                                                'expression')
            command.add_argument('--generic', action='store_true',
                                 help=f'also run the cases marked `generic` on the {GENERIC} S3 image '
                                      f'({EVERYTHING} always does)')
        if name == 'run':
            command.add_argument('--long', action='store_true',
                                 help='run each clock case for 180 s, not 75 s; it selects no other cases')
            command.add_argument('--attended', action='store_true',
                                 help='a person is at the bench and answers: start the cases that need one too')
            command.add_argument('--events', action='store_true',
                                 help='for a client: events as JSON lines on stdout, answers and a stop on stdin '
                                      '(host/test/hil/README.md)')
            command.add_argument('--client', metavar='NAME', help='with --events, who answers the questions')
            command.add_argument('--probe-async', type=Path)
            command.add_argument('--probe-link', type=Path)
            command.add_argument('--stack-baseline', type=Path)
        if name == 'ledger':
            command.add_argument('--write', action='store_true', help='write the counts of the collected cases')
        if name == 'log':
            command.add_argument('--write', action='store_true')
            command.add_argument('--note', default='')
    args = parser.parse_args(argv)
    if args.command == 'status' and args.all and (args.target or args.lock_path):
        parser.error('--all covers every board; leave out TARGET and --lock-path')
    if args.command == 'recover' and args.lock_path and args.target in (None, ALL):
        parser.error("--lock-path is one board's lock; name the TARGET")
    if args.command in ('run', 'list'):
        check_selection(parser, args)
    if args.command == 'confirm':
        check_confirm(parser, args)
    try:
        if args.command in ('lock', 'unlock'):
            kind = selected_kind(args)
            path = board_lock_path(kind, args.lock_path)
            owner = BenchLock(path).clear_stale() if args.command == 'unlock' else read_lock(path)
            print(json.dumps(dict(path=str(path), owner=owner.to_dict() if owner else None,
                                  recovery_pending=recovery_path(path, kind).exists()), indent=2))
            return 0
        return {'run': run, 'list': list_cmd, 'confirm': confirm_cmd, 'status': status, 'review': review, 'log': log,
                'recover': recover, 'reruns': reruns_cmd, 'ledger': ledger_cmd}[args.command](args)
    except ERRORS as exc:
        print(f'ERROR {exc}', file=sys.stderr)
        return 3


def check_selection(parser, args):
    """Refuse options that contradict each other, before anything is read."""
    if args.command == 'run' and args.client and not args.events:
        parser.error('--client requires --events')
    named = [option for option, value in (('--ids', args.ids), ('--changed', args.changed is not None),
                                          ('--failed', args.failed)) if value]
    if len(named) > 1:
        parser.error(f'{" and ".join(named)} each select the cases; pass one of them')
    if args.command == 'run' and args.events and not (args.groups or named):
        parser.error('--events needs groups, --ids, --failed or --changed')
    if args.groups and (args.ids or args.changed is not None):
        parser.error(f'{named[0]} selects the cases itself; leave out the groups')
    if args.worktree and args.changed is None:
        parser.error('--worktree requires --changed')
    if args.generic and named:
        parser.error(f'{named[0]} decides itself what runs on {GENERIC}')


def check_confirm(parser, args):
    ways = [option for option, value in (('--by-agent', args.by_agent), ('--client', args.client),
                                         ('--withdraw', args.withdraw), ('--json', args.json)) if value]
    if len(ways) > 1:
        parser.error(f'{" and ".join(ways)} exclude each other')
    if ways and ways != ['--json'] and not args.name:
        parser.error(f'{ways[0]} needs the NAME of a harness')


if __name__ == '__main__':
    sys.exit(main())
