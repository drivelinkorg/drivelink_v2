"""The raw smokes on each main board, against a made-up board and serial port (hw_tests/D-66, hw_tests/D-69)."""
from __future__ import annotations

import argparse
from contextlib import nullcontext
import importlib
import socket
import sys
from types import SimpleNamespace

import pytest

from bench.boards import ADAPTERS, adapter
from bench.layout import Snapshot
from hil import _helpers, test_core
import hil.test_uart_comm  # noqa: F401  (puts firmware/test/uart_comm on the path)
from hil.tests.raw_board import UID, Board, Clock, Port, PortGone, list_ports
import protocol

SMOKES = ('smoke_core_firmware', 'smoke_safety_firmware', 'smoke_h723_cdc', 'smoke_protocol_firmware')
BOTH = pytest.mark.parametrize('kind', ADAPTERS)


class Bench:
    """The smokes on a made-up board of one kind. pyserial needn't be installed."""

    def __init__(self, monkeypatch, kind, **options):
        self.adapter = adapter(kind)
        self.clock = Clock()
        options.setdefault('watchdog_s', 5)
        self.board = Board(self.clock, self.adapter.identity, usb=not self.adapter.keeps_port, **options)
        self.opened = []
        serial = SimpleNamespace(Serial=self.serial, SerialException=PortGone)
        tools = SimpleNamespace(list_ports=list_ports(self.board))
        for name in SMOKES:
            monkeypatch.delitem(sys.modules, name, raising=False)
        monkeypatch.setitem(sys.modules, 'serial', serial)
        monkeypatch.setitem(sys.modules, 'serial.tools', tools)
        self.core = importlib.import_module('smoke_core_firmware')
        self.safety = importlib.import_module('smoke_safety_firmware')
        self.protocol = importlib.import_module('smoke_protocol_firmware')
        for module in (protocol, self.core, self.safety, self.protocol, importlib.import_module('smoke_h723_cdc')):
            monkeypatch.setattr(module, 'time', self.clock)

    def serial(self, port=None, baudrate=None, **options):
        self.opened.append(baudrate)
        return Port(self.board, port, baudrate, **options)

    def args(self, *more):
        return [*self.adapter.raw_args('COM7', UID.upper()), *more]

    def client(self, *args):
        parser = argparse.ArgumentParser()
        self.core.add_link_args(parser)
        return self.core.Client(parser.parse_args(args or self.args()))

    def crash_kinds(self):
        return [kind for kind, _ in self.board.resets if kind != 'reboot']


@pytest.fixture
def bench(monkeypatch):
    yield lambda kind, **options: Bench(monkeypatch, kind, **options)
    for name in SMOKES:
        sys.modules.pop(name, None)  # they hold the fake


# -- the port and the identity --------------------------------------------------------------------


@BOTH
def test_a_smoke_accepts_the_board_of_its_adapter_only(bench, kind):
    rig = bench(kind)
    info = rig.client().connect()
    assert (info['image'], info['device_id']) == (rig.adapter.identity.image, rig.board.device_id.hex())
    other = next(entry for entry in ADAPTERS.values() if entry.kind != kind)
    rig.board.identity = other.identity
    with pytest.raises(TimeoutError, match='did not boot'):
        rig.client().connect()


def test_a_board_that_reports_another_uid_is_refused(bench):
    rig = bench('h723')
    rig.board.device_id = bytes(12)
    with pytest.raises(TimeoutError, match=f'did not boot: the board on the port of {UID} is 0000'):
        rig.client().connect()


def test_by_hand_a_smoke_expects_the_s3(bench):
    rig = bench('esp32s3')
    assert ['--port', 'COM7', '--baud', '921600', '--identity', rig.core.S3_DEVKIT] == rig.args()
    assert rig.client('--port', 'COM7').info()['count'] == 2
    assert rig.opened == [921600]


def test_the_fixed_port_is_opened_once(bench):
    rig = bench('esp32s3')
    smoke = rig.client()
    smoke.connect()
    smoke.reboot()
    assert len(rig.opened) == 1
    assert rig.board.resets[0][0] == 'reboot'


def test_the_usb_port_is_found_again_after_a_reboot(bench):
    rig = bench('h723')
    smoke = rig.client()
    smoke.connect()
    assert smoke.port == 'COM7'
    smoke.reboot()
    assert smoke.port == 'COM8'
    assert rig.board.stale_handles == 0  # the first handle after the reboot was a stale one
    assert len(rig.opened) == 3
    assert smoke.uptime() < 5


def test_a_usb_board_that_does_not_reset_fails(bench):
    rig = bench('h723', faults=False)
    smoke = rig.client()
    smoke.connect()
    with pytest.raises(TimeoutError, match='did not disconnect'):
        smoke.crash(.7)


def test_a_dead_fixed_port_is_not_reopened(bench):
    rig = bench('esp32s3')
    smoke = rig.client()
    smoke.serial.alive = lambda: False
    with pytest.raises(PortGone):
        smoke.connect()


def test_another_boards_port_is_never_opened(bench, monkeypatch):
    rig = bench('h723')
    monkeypatch.setattr(rig.board, 'present', lambda: False)
    with pytest.raises(TimeoutError, match='did not boot'):
        rig.client().connect()
    assert not rig.opened


def test_a_vdev_that_does_not_reboot_fails():
    with socket.create_server(('127.0.0.1', 0)) as server:
        port = importlib.import_module('smoke_core_firmware').TcpPort(f'tcp://127.0.0.1:{server.getsockname()[1]}', .01)
        peer, _ = server.accept()
        peer.sendall(b'status')
        with pytest.raises(TimeoutError, match='did not reboot'):
            port.wait_closed(.1)
        assert port.read(16) == b''
        peer.close()
        port.wait_closed(5)
        port.close()


@pytest.mark.parametrize('args', (('--no-crash',), ('--bench', '--wdt', '--no-crash')))
def test_the_crash_is_left_out_of_a_bench_run_only(bench, args):
    rig = bench('esp32s3')
    with pytest.raises(AssertionError, match='--no-crash requires'):
        rig.safety.main(rig.args(*args))


# -- crashes --------------------------------------------------------------------------------------


@BOTH
def test_a_crash_waits_until_the_startup_is_healthy(bench, kind):
    rig = bench(kind, uptime_us=500_000)
    smoke = rig.client()
    smoke.connect()
    for _ in range(2):
        smoke.crash(.7, counted=True)
    assert all(3 <= up < 5 for _, up in rig.board.resets), rig.board.resets


@BOTH
def test_a_crash_after_the_count_cleared_is_refused(bench, kind):
    rig = bench(kind, uptime_us=31_000_000)
    smoke = rig.client()
    smoke.connect()
    with pytest.raises(AssertionError, match='the crash count has cleared'):
        smoke.crash(.7, counted=True)
    assert not rig.board.resets


# A record of each board, and one field of it that is wrong.
@pytest.mark.parametrize('kind, args, wrong', (
    ('esp32s3', (), dict(cause=0x10000)), ('esp32s3', (), dict(address=4)), ('esp32s3', (), dict(pc=0)),
    ('esp32s3', (), dict(kind=2)), ('esp32s3', (), dict(elf=bytes(32))),
    ('h723', (), dict(cause=0)), ('h723', (), dict(cause=0x100)), ('h723', (), dict(address=4)),
    ('h723', (), dict(pc=0)), ('h723', (), dict(kind=2)), ('h723', (), dict(elf=bytes(32))),
    ('esp32s3', ('--wdt',), dict(pc=0)), ('esp32s3', ('--wdt',), dict(cause=1)),
    ('esp32s3', ('--wdt',), dict(kind=1)), ('esp32s3', ('--wdt',), dict(elf=bytes(32))),
    ('h723', ('--wdt',), dict(task=b'')), ('h723', ('--wdt',), dict(pc=1)), ('h723', ('--wdt',), dict(reset_reason=7)),
    ('h723', ('--wdt',), dict(kind=1)), ('h723', ('--wdt',), dict(address=4)),
    ('h723', ('--wdt',), dict(elf=bytes(32))),
))
def test_a_wrong_crash_record_fails(bench, kind, args, wrong):
    rig = bench(kind, record=wrong)
    with pytest.raises(AssertionError) as failure:
        rig.safety.main(rig.args('--bench', *args, *rig.adapter.crash_args()))
    assert 'elf_sha256' in str(failure.value)
    assert not rig.board.saved  # the smoke still took its module away


# -- whole smokes, with and without their fault injection -----------------------------------------


CASES = (('core', ('--safe-mode',), ['panic'] * 3), ('safety', ('--bench',), ['panic']),
         ('safety', ('--bench', '--wdt'), ['watchdog']))


@BOTH
@pytest.mark.parametrize('smoke', ('core', 'safety'))
def test_a_smoke_passes_on_the_normal_image(bench, kind, smoke):
    rig = bench(kind, bench=False)
    getattr(rig, smoke).main(rig.args())
    assert not rig.crash_kinds() and not rig.board.saved


@BOTH
def test_the_protocol_smoke_needs_every_answer(bench, monkeypatch, kind):
    rig = bench(kind)
    assert rig.protocol.main(rig.args()) == 0
    answer = rig.board.receive
    for silent in (0x23, 0x02):
        monkeypatch.setattr(rig.board, 'receive', lambda msg_type, payload, silent=silent: (
            b'' if msg_type == silent else answer(msg_type, payload)))
        assert rig.protocol.main(rig.args()) == 1


@BOTH
@pytest.mark.parametrize('smoke, options, crashes', CASES)
def test_a_smoke_passes_with_its_faults(bench, kind, smoke, options, crashes):
    rig = bench(kind)
    getattr(rig, smoke).main(rig.args(*options, *(rig.adapter.crash_args() if smoke == 'safety' else ())))
    assert rig.crash_kinds() == crashes
    assert not rig.board.saved and not rig.board.safe_mode
    assert rig.board.saved_values[0, 0, 4] == 500


@BOTH
@pytest.mark.parametrize('smoke, options, crashes', CASES)
def test_a_smoke_fails_without_its_faults(bench, kind, smoke, options, crashes):
    rig = bench(kind, faults=False)
    with pytest.raises((AssertionError, TimeoutError)):
        getattr(rig, smoke).main(rig.args(*options, *(rig.adapter.crash_args() if smoke == 'safety' else ())))
    assert not rig.crash_kinds()


@BOTH
def test_the_watchdog_smoke_needs_the_reset(bench, kind):
    rig = bench(kind, watchdog_s=60)  # the stalls work, the watchdog doesn't
    with pytest.raises((AssertionError, TimeoutError)):
        rig.safety.main(rig.args('--bench', '--wdt', *rig.adapter.crash_args()))
    assert not rig.crash_kinds()


@BOTH
def test_the_safety_smoke_fails_without_its_command_frames(bench, monkeypatch, kind):
    rig = bench(kind, bench=False)
    monkeypatch.setattr(rig.safety, 'command_group_payload', lambda epoch, counter, values: b'')
    with pytest.raises(TimeoutError):
        rig.safety.main(rig.args())


# -- the pytest cases -----------------------------------------------------------------------------


@BOTH
def test_the_cases_pass_the_board_to_the_smokes(monkeypatch, kind):
    calls, saved = [], []
    monkeypatch.setattr(test_core, 'run_uart_comm_script', lambda *args, timeout: calls.append(args))
    monkeypatch.setattr(test_core, 'preflight', lambda device, extra_refs: ({}, Snapshot('id', [], [], [])))
    monkeypatch.setattr(test_core, 'preserve_layout',
                        lambda device, info, snapshot: saved.append(snapshot.temporary) or nullcontext())
    board = adapter(kind)
    context = SimpleNamespace(target='bench', protocol_port='COM99', board=board,
                              inventory=SimpleNamespace(main=SimpleNamespace(device_id=UID)))
    test_core.test_smoke_safety_wdt(context, None)
    test_core.test_smoke_core_safe_mode(context, None)
    test_core.test_smoke_safety_bench(context, None)
    test_core.test_smoke_protocol_firmware(context, None)
    test_core.test_smoke_sources_firmware(context, None, SimpleNamespace(path=lambda name: name))
    link = board.raw_args('COM99', UID)
    assert link[:2] == (['--port', 'COM99'] if board.keeps_port else ['--uid', UID])
    assert calls == [
        ('smoke_safety_firmware.py', *link, '--bench', '--wdt', *board.crash_args()),
        ('smoke_core_firmware.py', *link, '--safe-mode'),
        ('smoke_safety_firmware.py', *link, '--bench', *board.crash_args()),
        ('smoke_protocol_firmware.py', *link),
        ('smoke_sources_firmware.py', *link, '--pairs', str(board.source_pairs), '--report', 'smoke_sources.json')]
    assert saved == [[(112, 'safety_mock')], [(112, 'f3b_motor'), (113, 'f3b_encoder'), (115, 'f3b_fusion')],
                     [(112, 'safety_mock')]]


@BOTH
def test_on_vdev_the_smokes_get_its_address(monkeypatch, kind):
    calls = []
    monkeypatch.setattr(test_core, 'run_uart_comm_script', lambda *args, timeout: calls.append(args))
    monkeypatch.setattr(test_core, 'run_saving_smoke',
                        lambda bench, device, modules, *args: test_core.run_smoke(bench, device, *args))
    board = adapter(kind)
    context = SimpleNamespace(target='vdev', board=board, inventory=SimpleNamespace(main=SimpleNamespace(device_id=UID)))
    vdev = SimpleNamespace(endpoint='tcp://127.0.0.1:5', reboot=lambda save: None)
    test_core.test_smoke_protocol_firmware(context, vdev)
    test_core.test_smoke_safety_bench(context, vdev)
    test_core.test_smoke_sources_firmware(context, vdev, SimpleNamespace(path=lambda name: name))
    link = board.raw_args(vdev.endpoint, UID)
    assert calls == [
        ('smoke_protocol_firmware.py', *link),
        ('smoke_safety_firmware.py', *link, '--bench', '--no-crash'),
        ('smoke_sources_firmware.py', *link, '--pairs', str(board.source_pairs), '--report', 'smoke_sources.json',
         '--seconds', '5')]


@pytest.mark.parametrize('end, raised, reason', (
    ('assert x\nAssertionError: (1, 2)\nmore', AssertionError, 'AssertionError: (1, 2)'),
    ('wait()\nTimeoutError: AssertionError', RuntimeError, 'TimeoutError: AssertionError'),
    (None, RuntimeError, 'no traceback')))
def test_only_a_failed_check_of_a_smoke_is_an_assertion(end, raised, reason):
    trace = 'Traceback (most recent call last):\n  File "smoke.py", line 3, in <module>\n    '
    first = trace + 'x\nAssertionError: an earlier one\n\nDuring handling of the above exception\n\n'
    error = _helpers.script_error('smoke.py', 1, 'a warning' if end is None else first + trace + end)
    assert type(error) is raised and str(error) == f'smoke.py ended with exit code 1: {reason}'


@BOTH
def test_a_wrong_answer_ends_the_protocol_smoke_in_an_assertion(bench, monkeypatch, kind):
    rig = bench(kind)
    monkeypatch.setattr(rig.protocol, 'run_checks', lambda proto: [True, False, None])
    with pytest.raises(AssertionError, match='a wrong answer'):
        rig.protocol.main(rig.args())


@BOTH
def test_a_recovery_record_names_every_module_a_smoke_saves(bench, kind):
    for smoke, options, modules in (('core', ('--safe-mode',), test_core.CORE_MODULES),
                                    ('safety', (), test_core.SAFETY_MODULES)):
        rig = bench(kind, bench=smoke == 'core')
        getattr(rig, smoke).main(rig.args(*options))
        assert rig.board.added == modules
