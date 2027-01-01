"""Hardware-free tests of the runner: flash safety, retry, restore, recovery and evidence."""
from argparse import Namespace
from contextlib import contextmanager, nullcontext, redirect_stderr, redirect_stdout
from datetime import datetime, timedelta, timezone
import functools
import hashlib
import io
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
from threading import Barrier
import unittest
from unittest.mock import Mock, patch
import zlib

sys.path[:0] = [str(Path(__file__).resolve().parents[2]), str(Path(__file__).resolve().parents[1])]
import hil
import bench_fw
import h723_image
import h723_ota
import wsl_serial
from bench import CliError, Snapshot, boards, confirm, load_inventory, write_json
from bench.lock import (LOCK_ENV, OWNER_ENV, BenchLock, BenchLockError, bench_lock_path,
                        board_lock_path, recovery_path)
from bench.ota_return import is_home
from bench.safety import checked_board
from bench.stacks import require_baseline
from bench.swd_dump import LOADER_ENGINE
from bench.tests.fakes import OtaBoard, private_locks
from bench.tests.test_swd_dump import boot_record, memory
from hilrun.selection import by_groups
from ota_fixture import ota_fixture
from runner_fakes import bench_file, case, confirmed, empty_report, fake_bench, phases, real_cases, run_args

RECOVERY_CASE = boards.WeActH723.recovery_cases
RUN = dict(id='demo', target='s3', groups=['core'], filters=dict(ids=None, failed=False, changed=None, only=None, generic=False),
           started='2026-12-08', ended='2026-12-08', git={'sha': '1234567'})


def ota_bytes(seq, state=2):
    data = bytearray(b'\xff' * 8192)
    head = struct.pack('<I', seq)
    struct.pack_into('<I20xII', data, 0, seq, state, zlib.crc32(head, 0xffffffff))
    return bytes(data)


def led(pattern):
    """A fake `led_trace` of GP26: 5 ms samples of `pattern(ms)` until `until` stops it or time runs out."""
    def trace(pin, duration_s, *, until=None):
        assert pin == 26
        samples = []
        for ms in range(0, int(duration_s * 1000), 5):
            samples.append((ms * 1000, pattern(ms)))
            if until is not None and until(samples):
                break
        return samples
    return trace


def two_blinks(ms):
    """The loader's hold without a valid app: 2 x 150/150 ms, then 1100 ms off."""
    phase = ms % 1700
    return 1 if phase < 600 and phase % 300 < 150 else 0


class HilTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.run = Path(temp.name).resolve() / 'demo'  # Windows runners' TEMP is an 8.3 short name
        self.run.mkdir()
        self.inventory = load_inventory(bench_file(self.run))
        self.args = run_args(self.run, self.inventory.path)
        private = patch.dict(os.environ, private_locks(self.run))
        private.start()
        self.addCleanup(private.stop)

    def new_run(self, *groups, kind='esp32s3', cases=(), report=None):
        """A run of `groups` over `cases`, in the folder of this test."""
        return hil.Run(self.args, self.run, empty_report() if report is None else report,
                       by_groups(kind, groups or ('everything',)), cases)

    def execute_untouched(self, run, *, fixture=None, refused=None):
        """Execute `run` with these ports, up to an error with the text `refused`. No board may be opened."""
        with patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': fixture}), \
                patch.object(hil, 'cli_defaults', side_effect=ValueError('leave board untouched')), \
                patch.object(boards, 'Device') as connect, BenchLock(self.args.lock_path) as lock, \
                self.assertRaisesRegex((RuntimeError, ValueError), refused) if refused else nullcontext():
            run.execute(lock)
        connect.assert_not_called()
        return run.report['tests']

    def test_parallel_clock_runs_overlap_and_reports_worst_verdict(self):
        chosen = [(by_groups(kind, ('clock',)), [], {}) for kind in ('esp32s3', 'h723')]
        both_started = Barrier(2)
        both_restored = Barrier(2)

        def run_board(_args, selection, _cases, _asked, _events, _held):
            path = self.run / f'{selection.kind}.lock'
            with BenchLock(path):
                both_started.wait(timeout=5)
                self.assertTrue(all((self.run / f'{kind}.lock').exists() for kind in ('esp32s3', 'h723')))
                both_restored.wait(timeout=5)
            return {'verdict': 'pass' if selection.kind == 'esp32s3' else 'fail'}

        with patch.object(hil, 'run_board', side_effect=run_board):
            self.assertEqual(hil.run_parallel_clock(self.args, chosen, hil.Events(), hil.wiring.RunWiring()), hil.EXIT['fail'])
        self.assertFalse(list(self.run.glob('*.lock')))

    def test_parallel_clock_selects_only_clock_cases_from_full_catalog(self):
        self.args.target = 'all'
        self.args.groups = ['clock']
        self.args.parallel_clock = True
        self.args.lock_path = None

        def ports(inventory):
            return {'main': {'esp32s3': 'COM1', 'h723': 'COM2'}[inventory.main.kind], 'fixture': None}

        locks = {LOCK_ENV: str(self.run / 'bench.lock'),
                 'DRIVELINK_H723_BENCH_LOCK': str(self.run / 'bench-h723.lock')}
        with patch.dict(os.environ, locks), patch.object(hil, 'run_targets', return_value=['esp32s3', 'h723']), \
                patch.object(hil, 'collected_cases', return_value=real_cases()), \
                patch.object(hil, 'available_ports', side_effect=ports), \
                patch.object(hil, 'run_board', return_value={'verdict': 'pass'}) as run_board:
            self.assertEqual(hil.run_selected(self.args, hil.Events()), hil.EXIT['pass'])

        self.assertEqual(run_board.call_count, 2)
        for call in run_board.call_args_list:
            _, selection, catalog, _, _, _ = call.args
            self.assertTrue(any(c['group'] == 'measured' for c in catalog))
            self.assertEqual([(c['group'], image) for c, image in selection.pick(catalog)], [('clock', 'normal')] * 3)

    def test_parallel_clock_ctrl_c_reports_restore_error(self):
        chosen = [(by_groups(kind, ('clock',)), [], {}) for kind in ('esp32s3', 'h723')]
        events = hil.Events()

        def run_board(_args, selection, _cases, _asked, _events, _held):
            return {'verdict': 'stopped' if selection.kind == 'esp32s3' else 'error'}

        with patch.object(hil, 'wait', side_effect=KeyboardInterrupt), \
                patch.object(hil, 'run_board', side_effect=run_board):
            self.assertEqual(hil.run_parallel_clock(self.args, chosen, events, hil.wiring.RunWiring()), hil.EXIT['error'])
        self.assertEqual(events.stopped, hil.INTERRUPTED)

    def test_parallel_clock_rejects_wired_selection_before_either_board_runs(self):
        args = Namespace(parallel_clock=True, generic=False)
        chosen = [(by_groups(kind, ('clock',)), [case('test_time.py::test_time_sync[idle]', group='clock', needs=('bare', 'fixture'))], {})
                  for kind in ('esp32s3', 'h723')]
        plan = dict(boards=[dict(port='COM1'), dict(port='COM2')], cases=[])
        with patch.object(hil, 'run_targets', return_value=['esp32s3', 'h723']), \
                patch.object(hil, 'select', return_value=chosen), patch.object(hil, 'make_plan', return_value=plan), \
                patch.object(hil, 'run_board') as run_board, patch.object(hil, 'ask_wiring') as ask_wiring:
            with self.assertRaisesRegex(ValueError, 'unwired clock cases'):
                hil.run_selected(args, hil.Events())
        run_board.assert_not_called()
        ask_wiring.assert_not_called()

    def test_parallel_clock_stop_waits_for_both_restore_paths(self):
        chosen = [(by_groups(kind, ('clock',)), [], {}) for kind in ('esp32s3', 'h723')]
        events = hil.Events()
        both_started = Barrier(2)
        stop_sent = Barrier(2)
        finished = []

        def run_board(_args, selection, _cases, _asked, stream, _held):
            both_started.wait(timeout=5)
            if selection.kind == 'esp32s3':
                stream.stop('test stop')
            stop_sent.wait(timeout=5)
            with self.assertRaisesRegex(hil.Stopped, 'test stop'):
                stream.check()
            finished.append(selection.kind)
            return {'verdict': 'stopped'}

        with patch.object(hil, 'run_board', side_effect=run_board):
            self.assertEqual(hil.run_parallel_clock(self.args, chosen, events, hil.wiring.RunWiring()), hil.EXIT['stopped'])
        self.assertCountEqual(finished, ['esp32s3', 'h723'])

    def test_h723_reporting_is_independent_of_s3_lock_and_recovery(self):
        self.args.target, self.args.groups, self.args.lock_path = 'h723', ['core'], None
        cdc = case('test_h723.py::test_h723_cdc', boards=('h723',))
        s3 = self.run / 'bench.lock'
        with patch.dict(os.environ, {LOCK_ENV: str(s3), 'DRIVELINK_H723_BENCH_LOCK': ''}):
            h723 = board_lock_path('h723')
            recovery_path(s3).touch()
            with BenchLock(s3), patch.object(hil, 'collect', return_value=[cdc]), \
                    patch.object(hil, 'available_ports', return_value={'main': None}), \
                    redirect_stdout(io.StringIO()):
                self.assertNotEqual(s3, h723)
                self.assertEqual(hil.run(self.args), 2)
                report = hil.read_json(next(self.run.glob('*/report.json')))
                self.assertEqual((report['run']['target'], report['run']['board_kind']), ('h723', 'h723'))
                self.assertEqual(report['tests'][0]['reasons'], ['main protocol port unavailable'])
                recovery_path(h723, 'h723').touch()
                self.assertEqual(hil.run(self.args), 3)
        self.assertTrue(recovery_path(s3).is_file())
        self.assertTrue(recovery_path(h723, 'h723').is_file())

    def test_h723_recover_double_nrst_reaches_rom_dfu_only_for_a_holding_loader(self):
        from bench.inventory import PortUnavailable

        def install(ms):
            return 1 if ms % 500 < 400 else 0

        fixture = Mock(reset_targets={'h723': 2}, led_pin=26)
        fixture.reset_target_for.return_value = 2
        inventory = Mock(fixture=fixture)
        inventory.main.kind, inventory.main.device_id = 'h723', '13003B000251353036343835'
        inventory.main.protocol.resolve.side_effect = PortUnavailable('absent')
        client, yes = Mock(), Mock(return_value=True)  # yes: the wiring is confirmed
        opened = Mock()
        opened.return_value.__enter__ = Mock(return_value=client)
        opened.return_value.__exit__ = Mock(return_value=False)
        log = self.run / 'recovery-flash.log'
        with patch.dict(os.environ, {'DRIVELINK_H723_BENCH_LOCK': ''}), redirect_stdout(io.StringIO()):
            lock = Mock(path=board_lock_path('h723'))
            client.led_trace.side_effect = led(two_blinks)
            with patch.object(bench_fw, 'h723_wait_dfu', side_effect=[None, 'USB1']) as wait:
                self.assertTrue(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened,
                                                   programmer='cli', sleep=Mock()))
            opened.assert_called_once_with(inventory, 'h723')
            self.assertEqual(client.timed_reset_pulse.call_count, 2)
            self.assertEqual([call.kwargs['timeout'] for call in wait.call_args_list], [0, 10])
            self.assertLess(client.led_trace.call_args.args[1], 60)
            yes.assert_called_once_with()

            # The wiring is not confirmed: asked after the hold was seen, and no pulse.
            client.reset_mock()
            no = Mock(side_effect=lambda: client.led_trace.assert_called_once())
            with patch.object(bench_fw, 'h723_wait_dfu', return_value=None):
                self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, no, open_fixture=opened, programmer='cli'))
            no.assert_called_once_with()
            client.timed_reset_pulse.assert_not_called()
            yes.reset_mock()

            # Still installing (or restarting, or rolling back): no blink code on the LED, so no pulse.
            client.reset_mock()
            client.led_trace.side_effect = led(install)
            with patch.object(bench_fw, 'h723_wait_dfu', return_value=None):
                self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened,
                                                    programmer='cli', sleep=Mock(), hold_wait_s=10))
            client.timed_reset_pulse.assert_not_called()
            yes.assert_not_called()

            # The loader holds but never opened the window: the run stops with the hold guidance.
            client.led_trace.side_effect = led(two_blinks)
            with patch.object(bench_fw, 'h723_wait_dfu', return_value=None), \
                    self.assertRaisesRegex(RuntimeError, 'did not bring the H723 into ROM DFU.*K1'):
                boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened, programmer='cli', sleep=Mock())

            # Already in DFU, a CDC port that answers, no NRST binding or another lock: no fixture and no question.
            opened.reset_mock()
            yes.reset_mock()
            with patch.object(bench_fw, 'h723_wait_dfu', return_value='USB1'):
                self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened, programmer='cli'))
            inventory.main.protocol.resolve.side_effect = None
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened, programmer='cli'))
            fixture.reset_targets = {}
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened, programmer='cli'))
            fixture.reset_targets = {'h723': 2}
            fixture.led_pin = None
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, yes, open_fixture=opened, programmer='cli'))
            fixture.led_pin = 26
            self.assertFalse(boards.h723_reach_dfu(inventory, Mock(path=self.run / 'other.lock'), log, yes,
                                                open_fixture=opened, programmer='cli'))
            opened.assert_not_called()
            yes.assert_not_called()

    def test_measured_cases_are_not_run_on_a_bare_inventory(self):
        run = self.new_run('measured', cases=[c for c in real_cases() if 'encoder' in c['nodeid'] or 'stall_rec' in c['nodeid']])
        self.execute_untouched(run)
        self.assertEqual([row['id'] for row in run.report['tests']],
                         ['test_fixture.py::test_fixture_encoder', 'test_fixture.py::test_fixture_stall_recovery'])
        self.assertEqual(hil.overall(run.report), 'deferred')
        for row in run.report['tests']:
            self.assertEqual(row['reasons'], ['missing equipment: fixture'])
            self.assertEqual(row['attempts'], [])

    def test_h723_measured_cases_fail_closed_without_fixture_roles(self):
        text = self.inventory.path.read_text(encoding='utf-8')
        signals = text[text.index('[harness.fixture.h723.fixture_roles]'):text.index('# Harness A')]
        bench_file(self.run, 'fixture', text=text.replace(signals, ''))
        qualified = [c for c in real_cases() if c['nodeid'] == RECOVERY_CASE + 'test_h723_fixture_qual']

        # Both groups need a confirmation of the harness (hw_tests/D-12).
        for group, number in (('measured', 9), ('recovery', 15)):
            rows = self.execute_untouched(self.new_run(group, kind='h723', cases=real_cases()), fixture='COM11')
            self.assertEqual([row['verdict'] for row in rows], ['deferred'] * number)
            self.assertEqual({reason for row in rows for reason in row['reasons']}, {confirm.not_confirmed('fixture')})

        confirmed(self.inventory.path)
        self.execute_untouched(self.new_run('measured', kind='h723', cases=real_cases()), fixture='COM11',
                               refused='missing .*fixture_roles')
        # Recovery only checks reset_target + led_pin and proceeds without fixture_roles.
        self.execute_untouched(self.new_run('recovery', kind='h723', cases=qualified), fixture='COM11',
                               refused='leave board untouched')

    def test_no_wired_case_starts_without_a_valid_confirmation(self):
        path = self.inventory.path
        text = bench_file(self.run, 'fixture').read_text(encoding='utf-8').replace(
            'unconnected = []', 'unconnected = ["PC1"]\nroles = { dir_b = "PC1" }')

        def confirmed_at(hours):
            confirm.confirm(path, 'fixture', 'terminal', confirm.question(confirm.read_bench(path), 'fixture')['digest'],
                            datetime.now(timezone.utc) + timedelta(hours=hours))

        def change():
            confirmed(path)
            path.write_text(text.replace('["PC1"]', '["PC1", "PB0"]'), encoding='utf-8')

        for name, before, started in (('none', lambda: None, False), ('valid', lambda: confirmed_at(-11.9), True),
                                      ('expired', lambda: confirmed_at(-12), False), ('in the future', lambda: confirmed_at(1), False),
                                      ('changed', change, False)):
            for kind, node in (('esp32s3', 'test_fixture.py::test_fixture_pwm'), ('h723', 'test_fixture.py::test_fixture_pwm'),
                               ('h723', RECOVERY_CASE + 'test_h723_fixture_qual')):
                with self.subTest(name, kind=kind, node=node):
                    path.write_text(text, encoding='utf-8')
                    confirm.withdraw('fixture')
                    before()
                    cases = [case(node, needs=('bare', 'fixture'), boards=(kind,))]
                    run = self.new_run('everything', kind=kind, cases=cases)
                    self.args.lock_path = board_lock_path(kind)
                    rows = self.execute_untouched(run, fixture='COM98', refused='leave board untouched' if started else None)
                    self.assertEqual({row['verdict'] for row in rows}, {'pending' if started else 'deferred'})
                    self.assertEqual(bool(run.report['bench']['confirmation']), started)

    def test_everything_runs_the_unwired_cases_and_names_the_wired_ones(self):
        cases = [c for c in real_cases() if 'esp32s3' in c['boards']
                 and any(name in c['nodeid'] for name in ('motor_real_no_motor', 'servo_real_no_servo', 'test_fixture_'))]
        unwired = [c for c in cases if 'fixture' not in c['needs']]
        wired = [c for c in cases if 'fixture' in c['needs']]
        self.assertEqual((len(unwired), len(wired)), (2, 9))
        text = self.inventory.path.read_text(encoding='utf-8')
        bench_file(self.run, 'fixture', text=text.replace('servo = 47\n', 'servo = 47\nenc_a = 41\nenc_b = 42\n'))
        rows = self.execute_untouched(self.new_run('everything', cases=cases), fixture='COM98', refused='leave board untouched')
        self.assertEqual([(row['id'], row['image']) for row in rows if row['verdict'] == 'pending'],
                         [(c['nodeid'], 'normal') for c in unwired])
        deferred = [row for row in rows if row['verdict'] == 'deferred']
        self.assertEqual(len(deferred), 9)
        self.assertTrue(all(row['reasons'] == [confirm.not_confirmed('fixture')] for row in deferred))

    def test_qualified_fixture_fails_closed_when_roles_or_port_missing(self):
        confirmed(bench_file(self.run, 'fixture'))
        self.execute_untouched(self.new_run('measured', cases=real_cases()), refused='qualified fixture coverage failure')

    def execute_wired(self, pytest):
        """Execute a wired run on a confirmed fake bench. Returns the run, its fakes and the error it ended with."""
        confirmed(bench_file(self.run, 'fixture'), by='agent')
        run = self.new_run('measured', cases=[c for c in real_cases() if c['checklist'] == ['HIL-FIXTURE-PICO']])
        (self.run / 'cli.exe').touch()

        def fake_build(mode, logfile, image=None):
            return hil.bench_fw.AppImage(self.run / f'{mode}.bin', 'a' * 64, 'v', 'drivelink_v2')

        with fake_bench(self.run, 'COM88', {'elf_sha256': 'a' * 64, 'running_slot': 0}, build=fake_build,
                        image=lambda path: fake_build('normal', None), pytest=pytest) as fakes, \
                BenchLock(self.args.lock_path) as lock:
            try:
                run.execute(lock)
            except BenchLockError as exc:
                return run, fakes, exc
        return run, fakes, None

    def test_qualified_fixture_delegates_fixture_lock_after_bench_lock(self):
        fix_lock = self.run / 'real-fixture.lock'

        def fake_pytest(argv, logfile, **kwargs):
            self.assertEqual(kwargs['env'][hil.FIXTURE_LOCK_ENV], str(fix_lock.resolve()))
            self.assertTrue(kwargs['env'][hil.FIXTURE_OWNER_ENV])
            self.assertTrue(fix_lock.exists())
            self.assertEqual(argv[argv.index('--confirmation') + 1], str(self.run / 'confirmation.json'))
            dest = logfile.parent
            (dest / 'junit.xml').touch()
            node = 'test_fixture.py::test_fixture_self_qualification'
            write_json(dest / 'session.json', {'results': {node: phases()}, 'guard_errors': {}})
            write_json(dest / 'deferred.json', {'deferred': []})
            return 0

        with patch.dict(os.environ, {hil.FIXTURE_LOCK_ENV: str(fix_lock)}):
            run, fakes, error = self.execute_wired(fake_pytest)
        self.assertIsNone(error)
        self.assertEqual(run.report['boards']['fixture'], {'board_id': '4bda4c051b115dbb', 'port': 'COM88'})
        self.assertEqual(run.report['bench']['confirmation'], hil.read_json(self.run / 'confirmation.json'))
        self.assertEqual(run.report['bench']['confirmation']['by'], 'agent')
        # The partition table comes from the normal build of the image the runner built.
        self.assertIn((hil.bench_fw.partition_table(hil.bench_fw.DEFAULT_IMAGE), 'partition-table.bin'), fakes.copies)
        self.assertFalse(fix_lock.exists())
        # The run and its recovery use a CLI copy that a later host build cannot replace.
        self.assertTrue((self.run / 'host-cli' / 'cli.exe').is_file())

    def test_a_busy_fixture_leaves_no_recovery_record(self):
        fix_lock, pytest = self.run / 'real-fixture.lock', Mock()
        with patch.dict(os.environ, {hil.FIXTURE_LOCK_ENV: str(fix_lock)}), BenchLock(fix_lock):
            _, fakes, error = self.execute_wired(pytest)
        self.assertEqual(error.path, fix_lock)
        pytest.assert_not_called()
        fakes.restore.assert_not_called()
        hil.require_recovered(self.args.lock_path)  # the next run may start

    def test_a_busy_bench_or_a_pending_recovery_is_an_error_before_the_board_is_opened(self):
        cases = [case('test_core.py::test_a')]
        for name in ('busy', 'corrupt', 'pending'):
            with self.subTest(name), patch.object(hil, 'collect', return_value=cases), \
                    patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': None}), \
                    patch.object(boards, 'Device') as device, redirect_stdout(io.StringIO()) as printed:
                self.args.lock_path.unlink(missing_ok=True)
                if name == 'corrupt':
                    write_json(self.args.lock_path, {'token': 'private-owner-token'})
                elif name == 'pending':
                    write_json(recovery_path(self.args.lock_path), {})
                if name == 'busy':
                    with BenchLock(self.args.lock_path):
                        code = hil.run(self.args)
                else:
                    code = hil.run(self.args)
                device.assert_not_called()
                self.assertEqual(code, 3)
                report = hil.read_report(max(self.run.glob('*/report.json')).parent)
                self.assertIn({'busy': 'held by pid', 'corrupt': 'malformed bench lock',
                               'pending': 'unresolved bench recovery'}[name], report['errors'][0])
                self.assertNotIn('private-owner-token', str(report) + printed.getvalue())

    def test_a_run_reclaims_a_stale_lock_and_reports_whose_it_was(self):
        write_json(self.args.lock_path, dict(pid=123, host=socket.gethostname(), command='old run',
                                            started='2026-12-08', token='stale-token', platform=sys.platform))
        with patch('bench.lock._pid_alive', side_effect=lambda pid: pid == os.getpid()), \
                patch.object(hil, 'collect', return_value=[case('test_core.py::test_a')]), \
                patch.object(hil, 'available_ports', return_value={'main': None}), redirect_stdout(io.StringIO()):
            self.assertEqual(hil.run(self.args), 2)
        report = hil.read_report(next(self.run.glob('*/report.json')).parent)
        self.assertEqual(report['bench']['stale_takeover']['reason'], 'stale_pid')
        self.assertNotIn('token', report['bench']['lock'])
        self.assertNotIn('token', report['bench']['stale_takeover']['previous'])
        self.assertFalse(self.args.lock_path.exists())

    def test_board_identity_verified_before_other_io(self):
        device = Mock()
        device.connect.return_value = dict(device_id='001122334455', firmware_version='0.3.2')
        with self.assertRaisesRegex(RuntimeError, 'expected physical board'):
            checked_board(device, '0123456789ab')
        device.assert_not_called()

    def test_checked_board_accepts_an_h723_with_ota_in_either_slot(self):
        uid = '0123456789abcdef01234567'
        answers = {'status': {'arm_state': 0, 'flags': 0}, 'instances': [{'type': 5, 'instance': 0}],
                   'groups': {'groups': []}, 'capture-status': {'state': 'idle', 'configured': False}}
        for slot in (0, 1):
            with self.subTest(slot=slot):
                ota = dict(state=0, pending_confirm=0, running_slot=slot, boot_slot=slot, capacity=917504)
                device = Mock(side_effect=lambda op, *args, ota=ota, **kwargs: ota if op == 'ota-status' else answers[op])
                device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4,
                                                   flags=4, link_trial_ms=0)
                self.assertEqual(checked_board(device, uid, 'h723')[2]['running_slot'], slot)
        ota = dict(state=0, pending_confirm=1, running_slot=1, boot_slot=0, capacity=917504)
        device = Mock(side_effect=lambda op, *args, **kwargs: ota if op == 'ota-status' else answers[op])
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4,
                                           flags=4, link_trial_ms=0)
        with self.assertRaisesRegex(RuntimeError, 'confirmed active boot slot'):
            checked_board(device, uid, 'h723')

    def test_review_and_log_keep_the_original_failure_evidence(self):
        artifact = self.run / 'test.log'
        artifact.touch()
        report = {
            'schema': 2, 'verdict': 'pass-after-rerun', 'errors': [], 'boards': {}, 'stacks': {},
            'run': RUN,
            'tests': [dict(verdict='pass-after-rerun', rerun=True, evidence=['test.log'])],
            'restore': dict(attempted=True, image='normal', image_verified=True, layout_verified=True,
                            disarmed=True, bench_refused=True),
            'artifacts': ['test.log'],
        }
        write_json(self.run / 'report.json', report)
        validated = hil.read_report(self.run)
        row = hil.draft_log(validated, self.run)
        self.assertIn('| HIL s3 core |', row)
        self.assertIn('1 pass-after-rerun', row)
        self.assertIn('1 test needed a rerun', row)
        self.assertEqual(hil.summary(validated), '1 pass-after-rerun; 1 rerun')
        artifact.unlink()
        with self.assertRaisesRegex(ValueError, 'invalid evidence path'):
            hil.read_report(self.run)
        write_json(self.run / 'report.json', dict(report, schema=1))
        with self.assertRaisesRegex(ValueError, 'schema 1; review and log read schema 2 only'):
            hil.read_report(self.run)

    def test_a_stopped_run_is_stopped_unless_a_case_failed_or_the_run_broke(self):
        stopped = dict(phase='test')
        for verdicts, errors, expected in ((('pass', 'stopped', 'pending'), [], 'stopped'), ((), [], 'stopped'),
                                           (('pass', 'fail', 'stopped'), [], 'fail'),
                                           (('pass', 'stopped'), ['restore failed'], 'error')):
            report = dict(empty_report(stopped=stopped), errors=errors, tests=[dict(verdict=v) for v in verdicts])
            self.assertEqual(hil.overall(report), expected)
        self.assertEqual(hil.EXIT['stopped'], 2)
        report = dict(empty_report(**dict(RUN, stopped=stopped)), verdict='stopped', tests=[dict(verdict='stopped')])
        report['restore']['attempted'] = False
        self.assertIn('Stopped in test.', hil.draft_log(report, self.run))

    def test_ota_data_refuses_pending_or_wrong_slot(self):
        self.assertEqual(bench_fw.active_slot(b'\xff' * 8192), 0)
        self.assertEqual(bench_fw.active_slot(ota_bytes(2)), 1)
        with self.assertRaisesRegex(ValueError, 'pending'):
            bench_fw.active_slot(ota_bytes(2, 1))
        table = self.run / 'partition.bin'
        table.write_bytes(b'table')
        flash = bench_fw.SlotFlash('COM99', self.inventory.main.device_id, table, self.run / 'flash.log')
        app = self.run / 'test.bin'
        app.write_bytes(b'firmware')
        image = bench_fw.AppImage(app, 'a' * 64, 'v', 'drivelink_v2')
        esp = Mock(CHIP_NAME='ESP32-S3')
        writer = Mock()
        esp.read_mac.return_value = bytes.fromhex(self.inventory.main.device_id)
        loader = esp.run_stub.return_value
        loader.read_flash.side_effect = [b'table', ota_bytes(2)]
        with self.assertRaisesRegex(RuntimeError, 'slot differs'):
            flash.program(esp, 0, image, writer)
        writer.assert_not_called()
        loader.read_flash.side_effect = [b'table', ota_bytes(2)]
        loader.sync_stub_detected = False  # a Mock attribute is truthy unless set
        flash.program(esp, 1, image, writer)
        self.assertIs(loader.sync_stub_detected, True)
        writer.assert_called_once_with(
            ['--baud', '460800', 'write_flash', '0x210000', str(app)], esp=loader)
        writer.reset_mock()
        esp.read_mac.return_value = bytes(6)
        with self.assertRaisesRegex(RuntimeError, 'ROM bootloader did not identify'):
            flash.program(esp, 1, image, writer)
        writer.assert_not_called()

    def test_flash_checks_image_digest(self):
        blob = bytearray(320)
        blob[0], blob[12], blob[23] = 0xe9, 9, 1
        blob[32:36] = bytes.fromhex('3254cdab')
        blob[48:51], blob[80:83] = b'v1\0', b't1\0'
        blob[176:208] = b'\xaa' * 32
        digest = hashlib.sha256(blob).digest()
        path = self.run / 'example.bin'
        path.write_bytes(blob + digest)
        self.assertEqual(bench_fw.app_image(path).elf_sha, 'aa' * 32)
        blob[160] = 5
        path.write_bytes(blob + digest)
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            bench_fw.app_image(path)

    def switchable_run(self, flash, active):
        """A run that has built the normal image ('a' * 64), on a board running `active`, and its report."""
        report = {'boards': {'main': {'images': []}}}
        run = self.new_run(report=report)
        run.images['normal'] = bench_fw.AppImage(self.run / 'test.bin', 'a' * 64, 'v', 'drivelink_v2')
        run.flash, run.verify, run.active = flash, Mock(), active
        return run, report

    def test_matching_image_skips_flash_and_failed_flash_clears_active_sha(self):
        run, report = self.switchable_run(Mock(), active='a' * 64)
        run.device = Mock()
        run.switch('normal')
        run.flash.write.assert_not_called()
        run.device.reboot.assert_not_called()
        self.assertFalse(report['boards']['main']['images'][0]['flashed'])
        # An H723 may still be in the boot that confirmed this image (hw_tests/D-60).
        run.kind = 'h723'
        run.switch('normal')
        run.flash.write.assert_not_called()
        run.device.reboot.assert_called_once_with(save=False)
        run.active = 'b' * 64
        run.flash.write.side_effect = TimeoutError('interrupted')
        with self.assertRaises(TimeoutError):
            run.switch('normal')
        self.assertIsNone(run.active)

    def test_restore_failure_preserves_guard(self):
        report = {'errors': [], 'restore': {}}
        run = self.new_run(report=report)
        run.guard = self.run / 'recovery.json'
        run.guard.touch()
        run.recovery = {'command': 'recover demo'}
        run.images['normal'] = Mock()
        with patch.object(hil, 'restore_board', side_effect=TimeoutError('offline')):
            run.restore()
        self.assertTrue(run.guard.is_file())
        self.assertEqual(report['restore']['recovery'], 'recover demo')
        self.assertEqual(hil.overall({**report, 'tests': []}), 'error')

    def test_h723_restore_refuses_wrong_mcu_and_an_unconfirmed_image_before_flashing(self):
        uid = '0123456789abcdef01234567'
        ota = dict(running_slot=1, boot_slot=0, state=0, pending_confirm=True, capacity=917504, elf_sha256='a' * 64)
        for info, message in ((dict(device_id=uid, firmware_version='0.3', mcu_kind=1, board_id=1), 'WeAct'),
                              (dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4), 'OTA state')):
            with self.subTest(message=message):
                device, flash = Mock(), Mock()
                device.connect.return_value = info
                device.side_effect = lambda op, *args, **kwargs: ota if op == 'ota-status' else {'arm_state': 0}
                with self.assertRaisesRegex(RuntimeError, message):
                    hil.restore_board(device, flash, 0, Mock(elf_sha='b' * 64), Snapshot(uid, [], [], []), {},
                                      kind='h723')
                flash.write.assert_not_called()

    def h723_restore_device(self, states):
        """A WeAct board whose `ota-status` answers come from `states`, in order (the last repeats)."""
        uid = '0123456789abcdef01234567'
        device = Mock()
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4)
        calls = []

        def answer(op, *args, **kwargs):
            calls.append(op)
            if op == 'ota-status':
                return states.pop(0) if len(states) > 1 else states[0]
            if op == 'bench-crash':
                return {'result': 1, 'detail': 9}
            return {'arm_state': 0}

        device.side_effect = answer
        return device, calls, Snapshot(uid, [], [], [])

    def test_h723_restore_follows_the_slot_an_ota_install_leaves(self):
        ota = dict(state=0, pending_confirm=False, capacity=917504)
        # The run's last write was an install that the loader finished after the host lost the board:
        # the record says slot 0, the board runs slot 1 confirmed. The restore installs normal over OTA.
        device, calls, snapshot = self.h723_restore_device([
            dict(ota, running_slot=1, boot_slot=1, elf_sha256='a' * 64),
            dict(ota, running_slot=0, boot_slot=0, elf_sha256='b' * 64)])
        flash = Mock()
        flash.write.return_value = 0
        result = {}
        with patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'):
            hil.restore_board(device, flash, 0, Mock(elf_sha='b' * 64), snapshot, result, kind='h723')
        flash.write.assert_called_once()
        self.assertEqual(flash.write.call_args.args[0], 1)
        self.assertEqual(result['slot'], 0)
        self.assertTrue(result['bench_refused'])
        self.assertNotIn('ota-abort', calls)

    def test_h723_restore_releases_an_uncommitted_upload(self):
        ota = dict(pending_confirm=False, capacity=917504, running_slot=0, boot_slot=0, elf_sha256='b' * 64)
        device, calls, snapshot = self.h723_restore_device([dict(ota, state=1), dict(ota, state=0)])
        flash = Mock()
        with patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'):
            hil.restore_board(device, flash, 0, Mock(elf_sha='b' * 64), snapshot, {}, kind='h723')
        self.assertIn('ota-abort', calls)
        flash.write.assert_not_called()  # it already ran the normal image

    def test_s3_restore_still_refuses_another_slot(self):
        ota = dict(state=0, pending_confirm=False, running_slot=1, boot_slot=1, elf_sha256='a' * 64)
        device, _, snapshot = self.h723_restore_device([ota])
        device.connect.return_value = dict(device.connect.return_value, mcu_kind=1, board_id=1)
        flash = Mock()
        with self.assertRaisesRegex(RuntimeError, 'OTA state'):
            hil.restore_board(device, flash, 0, Mock(elf_sha='b' * 64), snapshot, {})
        flash.write.assert_not_called()

    def s3_ota_images(self):
        """The normal image and the OTA candidate of a run, as files that carry their ELF."""
        images = []
        for name, seed in (('normal', 11), ('ota-candidate', 77)):
            path = self.run / f'{name}.bin'
            path.write_bytes(ota_fixture(seed, name, 4096, board_id=1, hwcaps_hash=7))
            images.append(bench_fw.app_image(path))
        return images

    @staticmethod
    def cut_off_states(normal, candidate):
        """The commands that leave a board in each state of an OTA case that was cut off."""
        return {'open upload': (('ota-begin', 512, '00' * 32),),
                'prepared upload': (('ota-upload', candidate.path, '--upload-only'),),
                'b pending': (('ota-upload', candidate.path, '--no-confirm'),),
                'b confirmed': (('ota-upload', candidate.path),),
                'a pending': (('ota-upload', candidate.path), ('ota-upload', normal.path, '--no-confirm'))}

    def restore_s3(self, board, normal, candidate, slot=0):
        flash, result = Mock(), {}
        pair = hil.OtaPair(normal, candidate) if candidate else None
        with patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'):
            hil.restore_board(board, flash, slot, normal, Snapshot(board.info['device_id'], [], [], []), result,
                              pair=pair)
        flash.write.assert_not_called()
        self.assertEqual(result, dict(slot=slot, image_verified=True, disarmed=True, layout_verified=True,
                                      bench_refused=True))

    def test_s3_restore_after_a_run_that_was_cut_off_in_its_ota_case(self):
        normal, candidate = self.s3_ota_images()
        states = {'home': (), **self.cut_off_states(normal, candidate)}
        for slot in (0, 1):
            for name, commands in states.items():
                board = OtaBoard(1, normal.elf_sha, slot)
                for command in commands:
                    board(*command)
                left = board.status()
                with self.subTest(state=name, slot=slot):
                    if commands:  # a record without a second image refuses it, as before
                        with self.assertRaisesRegex(RuntimeError, 'OTA state or active slot changed'):
                            self.restore_s3(board, normal, None, slot)
                        self.assertEqual(board.status(), left)
                    self.restore_s3(board, normal, candidate, slot)
                    self.assertTrue(is_home(board.status(), normal.elf_sha, slot))

    def test_s3_restore_refuses_an_image_that_is_not_of_the_run(self):
        normal, candidate = self.s3_ota_images()
        other = self.run / 'other.bin'
        other.write_bytes(ota_fixture(5, 'other', 4096, board_id=1, hwcaps_hash=7))
        for option in ((), ('--no-confirm',)):
            board = OtaBoard(1, normal.elf_sha)
            board('ota-upload', other, *option)
            left = board.status()
            with self.subTest(option=option), self.assertRaisesRegex(RuntimeError, 'did not leave this image or slot'):
                self.restore_s3(board, normal, candidate)
            self.assertEqual(board.status(), left)

    def test_restore_from_generic_goes_back_over_its_own_pair(self):
        """The OTA case on `generic` ends on `generic`, and only then the normal image is written (hw_tests/D-82)."""
        generic, candidate = self.s3_ota_images()
        normal, board = Mock(elf_sha='a' * 64), OtaBoard(1, generic.elf_sha)
        board('ota-upload', candidate.path, '--no-confirm')
        seen, flash = [], Mock()

        def write(slot, image):
            seen.append((slot, image, board.status()['elf_sha256'], board.pending))
            board.slots[slot] = image.elf_sha

        flash.write.side_effect = write
        with patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'):
            hil.restore_board(board, flash, 0, normal, Snapshot(board.info['device_id'], [], [], []), {},
                              pair=hil.OtaPair(generic, candidate))
        self.assertEqual(seen, [(0, normal, generic.elf_sha, False)])

    def test_h723_restore_after_a_run_that_was_cut_off_in_its_ota_case(self):
        normal, candidate = self.s3_ota_images()
        for name, commands in self.cut_off_states(normal, candidate).items():
            for recorded in (0, 1):  # the loader may have finished an install that the record doesn't know of
                board, flash = OtaBoard(1, normal.elf_sha), Mock()
                board.info.update(mcu_kind=3, board_id=4)
                for command in commands:
                    board(*command)
                waits = []
                connect = board.connect
                board.connect = lambda timeout=20, probe='info', connect=connect, waits=waits: (
                    waits.append(timeout), connect(timeout, probe))[1]

                def write(slot, image, board=board):
                    self.assertEqual((slot, image), (board.running, normal))
                    board('ota-upload', image.path)
                    return board.running

                flash.write.side_effect = write
                result = {}
                with self.subTest(state=name, recorded=recorded), patch.object(hil, 'checked_board'), \
                        patch.object(hil, 'verify_snapshot'):
                    hil.restore_board(board, flash, recorded, normal, Snapshot(board.info['device_id'], [], [], []),
                                      result, kind='h723', pair=hil.OtaPair(normal, candidate))
                    self.assertTrue(is_home(board.status(), normal.elf_sha, result['slot']))
                    self.assertEqual(flash.write.called, name == 'b confirmed')
                    self.assertEqual(waits[0], 45)  # the loader may still copy an image

    def test_recorded_ota_images_are_checked_before_a_write(self):
        normal, candidate = self.s3_ota_images()
        record = dict(ota_pair=hil.OtaPair(normal, candidate).to_record())
        board = boards.adapter('esp32s3')
        self.assertEqual(hil.recorded_pair(record, self.run, board), hil.OtaPair(normal, candidate))
        self.assertIsNone(hil.recorded_pair(dict(ota_pair=None), self.run, board))
        self.assertIsNone(hil.recorded_pair({}, self.run, board))
        wrong_elf = dict(record['ota_pair'], candidate=dict(record['ota_pair']['candidate'], elf_sha='f' * 64))
        with self.assertRaisesRegex(ValueError, 'is not the OTA image'):
            hil.recorded_pair(dict(ota_pair=wrong_elf), self.run, board)
        for image in (normal, candidate):
            saved = image.path.read_bytes()
            for change in (lambda path, saved=saved: path.write_bytes(saved + b' '), Path.unlink):
                change(image.path)
                with self.subTest(image=image.path.name), self.assertRaisesRegex(ValueError, 'missing or differs'):
                    hil.recorded_pair(record, self.run, board)
            image.path.write_bytes(saved)

    def test_the_h723_builds_image_b_once_for_the_ota_and_the_recovery_cases(self):
        built = []

        def build(logfile, mode):
            built.append(mode)
            path = self.run / 'built.bin'
            identity = mode.encode().ljust(32, b'.')
            path.write_bytes(h723_image.description(identity, b'0.3+b' if mode == 'variant' else b'0.3'))
            (self.run / 'drivelink_h723_loader.bin').write_bytes(b'loader')  # the build leaves it beside the app
            return Mock(path=path)

        ota = dict(id='test_ota.py::test_ota_bench', image='normal', verdict='pending')
        recovery = dict(id='test_h723_recovery.py::test_qual', image='normal', verdict='pending')
        for rows, modes in (([recovery], ['off', *boards.WeActH723.recovery_images]), ([ota], ['off', 'variant']),
                            ([ota, recovery], ['off', *boards.WeActH723.recovery_images])):
            run = self.new_run(kind='h723')
            run.kind, run.inventory, run.device, run.lock = 'h723', Mock(), Mock(), Mock()
            (self.run / 'variant.bin').unlink(missing_ok=True)
            built.clear()
            with self.subTest(modes=modes), patch.object(bench_fw, 'find_stm32_programmer'), \
                    patch.object(bench_fw, 'build_h723_app', side_effect=build), redirect_stdout(io.StringIO()):
                run.prepare_flash(None, rows)
                self.assertEqual(built, modes)
                self.assertEqual({name: (pair.baseline.path.name, pair.candidate.path.name)
                                  for name, pair in run.ota_pairs.items()},
                                 {'normal': ('normal.bin', 'variant.bin')} if ota in rows else {})

    def test_recover_brings_an_s3_back_from_its_ota_case(self):
        normal, candidate = self.s3_ota_images()
        (self.run / 'partition-table.bin').write_bytes(b'table')
        board = OtaBoard(1, normal.elf_sha)
        board('ota-upload', candidate.path)
        uid = self.inventory.main.device_id
        board.info['device_id'] = uid
        hil.save_recovery(self.run / 'snapshot.json', Snapshot(uid, [], [], []))
        cli = self.run / 'cli.exe'
        cli.write_bytes(b'cli')
        record = dict(run=str(self.run), inventory=str(self.inventory.path), board=self.inventory.main.name,
                      kind='esp32s3', inventory_sha=self.inventory.sha256, device_id=uid, cli=str(cli),
                      cli_sha256=hil.file_sha(cli), slot=0, normal_sha=normal.elf_sha, original_sha=normal.elf_sha,
                      mutated=True, partition_sha=hil.file_sha(self.run / 'partition-table.bin'), command='recover demo')
        guard = recovery_path(self.args.lock_path)
        with patch('bench.inventory.PortSpec.resolve', return_value='COM99'), \
                patch.object(hil, 'device_for', return_value=board), patch.object(hil, 'checked_board'), \
                patch.object(hil, 'verify_snapshot'), redirect_stdout(io.StringIO()):
            write_json(guard, record)  # a session without the OTA case can't have left this
            with self.assertRaisesRegex(RuntimeError, 'OTA state or active slot changed'):
                hil.recover_board('esp32s3', self.args.lock_path)
            self.assertTrue(guard.is_file())
            write_json(guard, dict(record, ota_pair=hil.OtaPair(normal, candidate).to_record()))
            hil.recover_board('esp32s3', self.args.lock_path)
        self.assertTrue(is_home(board.status(), normal.elf_sha, 0))
        self.assertFalse(guard.exists())

    def test_the_ota_candidate_is_built_only_for_a_pending_ota_case(self):
        built = []

        def build(mode, logfile, image=None):
            built.append((mode, image))
            seed, version = (77, candidate_version) if mode == 'ota-image' else (11, 'normal')
            path = self.run / 'built.bin'
            path.write_bytes(ota_fixture(seed, version, 4096, board_id=1, hwcaps_hash=7))
            return Mock(path=path)

        table = self.run / 'table.bin'
        table.write_bytes(b'table')
        core = dict(id='test_core.py::test_core', image='normal', verdict='pending')
        ota = dict(id='test_ota.py::test_ota_bench', image='normal')
        pair = [('normal', 'r8-xip'), ('ota-image', 'r8-xip')]
        candidate_version = 'f9-candidate'
        for verdict, modes in (('pending', pair), ('deferred', pair[:1]), (None, pair[:1])):
            run = self.new_run()
            run.inventory, run.device, run.lock = Mock(), Mock(), Mock()
            built.clear()
            with self.subTest(verdict=verdict), patch.object(bench_fw, 'build_app', side_effect=build), \
                    patch.object(bench_fw, 'partition_table', return_value=table), redirect_stdout(io.StringIO()):
                run.prepare_flash('COM99', [core, *([dict(ota, verdict=verdict)] if verdict else [])])
                self.assertEqual(built, modes)
                self.assertEqual(list(run.ota_pairs), ['normal'] if verdict == 'pending' else [])
        candidate_version = 'normal'  # the pair must differ in the version too
        with patch.object(bench_fw, 'build_app', side_effect=build), redirect_stdout(io.StringIO()), \
                patch.object(bench_fw, 'partition_table', return_value=table), \
                self.assertRaisesRegex(ValueError, 'distinct production candidate'):
            self.new_run().prepare_flash('COM99', [dict(ota, verdict='pending')])

    def h723_recovery_run(self):
        """A retained H723 run folder and its recovery record, as Run.execute leaves them."""
        uid = '0123456789abcdef01234567'
        inventory = self.inventory.path
        lock = self.run / 'bench-h723.lock'
        directory = self.run / '20261214-000000-abcdef0'
        directory.mkdir()
        identity = bytes.fromhex('cd' * 32)
        (directory / 'normal.bin').write_bytes(h723_image.description(identity) + b'app')
        mmap = directory / 'memory_map.json'
        mmap.write_bytes((bench_fw.H723_FIRMWARE / 'memory_map.json').read_bytes())
        hil.save_recovery(directory / 'snapshot.json', Snapshot(uid, [], [], []))
        built = self.run / 'drivelink-cli.exe'
        built.write_bytes(b'cli at the tested commit')
        cli = hil.retain_cli(built, directory)
        record = dict(run=str(directory.resolve()), inventory=str(inventory), board='h723', kind='h723',
                      inventory_sha=load_inventory(inventory, 'h723').sha256, device_id=uid, cli=str(cli),
                      cli_sha256=hil.file_sha(cli), slot=0, normal_sha=identity.hex(), original_sha='b' * 64,
                      mutated=True, memory_map_sha=hil.file_sha(mmap),
                      normal_bin_sha=hil.file_sha(directory / 'normal.bin'), command='recover demo')
        write_json(recovery_path(lock, 'h723'), record)
        return lock, directory, cli, recovery_path(lock, 'h723')

    def test_h723_recover_uses_pinned_artifacts_and_clears_only_after_verified_restore(self):
        lock, directory, cli, guard = self.h723_recovery_run()
        # A later run rebuilt the checkout the run's CLI came from.
        cli.write_bytes(b'cli from a later commit')
        with patch.object(hil, 'restore_board') as restore, self.assertRaisesRegex(ValueError, 'recovery CLI'):
            hil.recover_board('h723', lock)
        restore.assert_not_called()
        self.assertTrue(guard.is_file())
        cli.write_bytes(b'cli at the tested commit')

        # An edit of a board on no harness with the H723 leaves its inventory digest, and so its recovery, valid.
        inventory = Path(hil.read_json(guard)['inventory'])
        inventory.write_text(inventory.read_text(encoding='utf-8').replace('servo = 47\n', ''), encoding='utf-8')
        seen = []

        def restore_board(device, flash, slot, normal, snapshot, result, *, recovery_root, kind, pair):
            self.assertIsNone(pair)  # the record names no OTA case
            seen.append((device.cli_path, type(flash.flash), flash.flash.allow_existing_dfu, kind, slot,
                         normal.elf_sha, recovery_root))
            if len(seen) == 1:
                raise RuntimeError('saved layout differs')
            result.update(image_verified=True, layout_verified=True, disarmed=True)

        with patch.object(hil, 'restore_board', side_effect=restore_board):
            with self.assertRaisesRegex(RuntimeError, 'saved layout differs'):
                hil.recover_board('h723', lock)
            self.assertTrue(guard.is_file())
            self.assertFalse((directory / 'recovery-result.json').exists())
            self.assertEqual(self.recover('h723')[0], 0)
        self.assertEqual(seen[-1], (cli, h723_ota.H723OtaFlash, True, 'h723', 0, 'cd' * 32, directory))
        self.assertFalse(guard.exists())
        self.assertTrue(hil.read_json(directory / 'recovery-result.json')['layout_verified'])

    H723_UID = '0123456789abcdef01234567'
    LOADER_DESCRIPTOR = 0x08000400

    def rescue_bench(self, *, loader=True, boot_abi=1):
        """A recovery whose H723 answers only over ST-Link, until something is written to it over SWD."""
        from bench.inventory import PortUnavailable, PortSpec
        from bench.tests.fake_swd import FakeProgrammer, FakeTarget

        lock, directory, _, guard = self.h723_recovery_run()
        self.enterContext(patch.dict(os.environ, private_locks(self.run)))
        (directory / 'normal.bin').write_bytes((directory / 'normal.bin').read_bytes().ljust(200_000, b'\x5a'))
        record = hil.read_json(guard)
        record['normal_bin_sha'] = hil.file_sha(directory / 'normal.bin')
        if loader:
            (directory / 'loader.bin').write_bytes(b'\x11' * 300)
            record['loader_bin_sha'] = hil.file_sha(directory / 'loader.bin')
        write_json(guard, record)
        board = FakeTarget('h723', self.H723_UID)
        if boot_abi:
            for index, word in enumerate(struct.unpack('<3I', bench_fw.H723_LOADER_MAGIC + bytes((1, boot_abi, 0, 0)))):
                board.memory[self.LOADER_DESCRIPTOR + 4 * index] = word
        programmer = FakeProgrammer(board)
        self.enterContext(patch.object(boards.swd, 'open_probe', functools.partial(boards.swd.open_probe, run=programmer,
                                                                               sleep=Mock())))
        self.enterContext(patch.object(bench_fw, 'find_stm32_programmer', return_value='cli'))
        self.enterContext(patch.object(bench_fw, 'list_dfu_devices', return_value=[]))
        # The CDC port is gone until the app was written.
        self.enterContext(patch.object(PortSpec, 'resolve', side_effect=lambda: 'COM10' if board.resets else
                                       (_ for _ in ()).throw(PortUnavailable('absent'))))
        self.enterContext(patch.object(boards.CdcDevice, 'connect', side_effect=lambda timeout=20, probe='info':
                                       {'device_id': self.H723_UID} if board.resets else
                                       (_ for _ in ()).throw(CliError(('info',), 3, None, '', 'no port'))))
        restores = []

        def restore_board(device, flash, slot, normal, snapshot, result, *, recovery_root, kind, pair):
            restores.append(board.resets)
            if not board.resets:
                flash.write(slot, normal)  # the real writers: OTA, then DFU, neither can reach it
            result.update(image_verified=True)

        self.enterContext(patch.object(hil, 'restore_board', side_effect=restore_board))
        return lock, directory, guard, board, programmer, restores

    def recover_output(self, lock):
        with redirect_stdout(io.StringIO()) as out:
            hil.recover_board('h723', lock)
        return out.getvalue()

    def test_recover_writes_an_unreachable_h723_over_stlink_as_the_last_step(self):
        lock, directory, guard, board, programmer, restores = self.rescue_bench()
        output = self.recover_output(lock)
        self.assertEqual(restores, [0, 1])  # the USB routes first, then every check again on the written board
        app = (directory / 'normal.bin').read_bytes()
        self.assertEqual(board.flash, {0x08040000: app[131072:], 0x08020000: app[:131072]})  # its own loader stays
        write = programmer.calls[-1]
        self.assertLess(write.index('0x08040000'), write.index('0x08020000'))  # the vector table's sector last
        # The empty boot record ends the hold after three failed starts, which a debugger's reset does not.
        self.assertEqual(write[write.index('-w32'):], ['-w32', '0x38000000', '0x00000000', '-w32', '0x38000100',
                                                       '0x00000000', '-w32', '0x38000104', '0x5a5aa5a5', '-rst'])
        halts = [index for index, call in enumerate(programmer.calls) if '-halt' in call]
        self.assertLess(halts[0], len(programmer.calls) - 1)  # the dump was taken before the write
        self.assertTrue((directory / 'recovery-swd-dump.json').is_file())
        self.assertIn('the board keeps its loader', output)
        self.assertFalse(hil.read_json(directory / 'recovery-result.json')['rescue']['loader_written'])
        self.assertFalse(guard.exists())
        self.assertFalse(list(directory.glob('*.head.bin')) + list(directory.glob('*.tail.bin')))

    def test_a_rescue_writes_the_loader_only_when_the_boards_is_missing(self):
        lock, directory, guard, board, programmer, _ = self.rescue_bench(boot_abi=0)
        output = self.recover_output(lock)
        self.assertEqual(board.flash[0x08000000], b'\x11' * 300)
        write = programmer.calls[-1]
        self.assertLess(write.index('0x08000000'), write.index('0x08020000'))
        self.assertIn('Wrote the loader and the app', output)
        self.assertFalse(guard.exists())

    def test_a_rescue_without_a_saved_loader_writes_nothing_and_keeps_the_record(self):
        lock, _, guard, board, _, _ = self.rescue_bench(loader=False, boot_abi=0)
        with self.assertRaisesRegex(bench_fw.H723LoaderTooOld, 'the run folder keeps no loader; nothing was written'):
            self.recover_output(lock)
        self.assertEqual((board.flash, board.resets), ({}, 0))
        self.assertTrue(guard.is_file())

    def test_a_changed_saved_loader_is_refused(self):
        lock, directory, guard, board, _, _ = self.rescue_bench(boot_abi=0)
        (directory / 'loader.bin').write_bytes(b'another build')
        with self.assertRaisesRegex(ValueError, 'recorded loader, app or memory map'):
            self.recover_output(lock)
        self.assertEqual((board.flash, guard.is_file()), ({}, True))

    def test_an_interrupted_rescue_keeps_the_record_and_runs_again(self):
        lock, _, guard, board, programmer, _ = self.rescue_bench()
        programmer.fail = lambda arguments: 'USB lost' if '-w' in arguments else None
        with self.assertRaisesRegex(boards.swd.SwdError, 'USB lost'):
            self.recover_output(lock)
        self.assertTrue(guard.is_file())
        programmer.fail = None
        self.recover_output(lock)
        self.assertFalse(guard.exists())

    def test_a_cut_loader_write_is_repeated_though_its_descriptor_reads_well(self):
        lock, _, guard, board, programmer, _ = self.rescue_bench(boot_abi=0)

        def cut(command, values):
            if command == '-w' and values[1] == '0x08000000':
                board.memory |= {self.LOADER_DESCRIPTOR + 4 * index: word for index, word in enumerate(
                    struct.unpack('<3I', bench_fw.H723_LOADER_MAGIC + bytes((1, 1, 0, 0))))}
                return 'USB lost'
            return None

        programmer.fail_at = cut
        with self.assertRaisesRegex(boards.swd.SwdError, 'USB lost'):
            self.recover_output(lock)
        self.assertTrue(hil.read_json(guard)['loader_pending'])
        programmer.fail_at = None
        output = self.recover_output(lock)
        self.assertEqual(board.flash[0x08000000], b'\x11' * 300, output)
        self.assertFalse(guard.exists())

    def test_an_unreadable_loader_descriptor_counts_as_missing(self):
        lock, _, _, board, programmer, _ = self.rescue_bench()
        programmer.fail = lambda arguments: 'ECC error' if '0x08000400' in arguments else None
        with patch.object(boards.swd, 'READ_ATTEMPTS', 2):
            self.recover_output(lock)
        self.assertIn(0x08000000, board.flash)

    def test_a_rescue_waits_for_a_loader_that_copies_an_app(self):
        copying = memory(boot_record(boot_flags=LOADER_ENGINE))
        for ends, answers in ((True, True), (True, False), (False, False)):
            with self.subTest(ends=ends, answers=answers):
                lock, directory, guard, board, programmer, restores = self.rescue_bench()
                board.memory |= copying
                polls = []

                def wait(_seconds, board=board, polls=polls, ends=ends, answers=answers):
                    polls.append(1)
                    if ends and len(polls) == 3:
                        board.memory |= memory(boot_record())
                        board.resets += answers  # this bench's sign that USB is back

                with patch.object(boards.h723_wait_copied, '__kwdefaults__', {'sleep': wait}):
                    if ends:
                        self.recover_output(lock)
                        self.assertEqual((bool(board.flash), restores), (not answers, [0, 1]))
                    else:
                        with self.assertRaisesRegex(RuntimeError, 'still copies an app.*nothing was written'):
                            self.recover_output(lock)
                        self.assertEqual((board.flash, board.resets, guard.is_file()), ({}, 0, True))
                        self.assertFalse(programmer.commands('-halt'))
                shutil.rmtree(directory)

    def test_an_h723_that_answers_or_whose_port_is_in_use_is_not_rescued(self):
        from bench.inventory import PortSpec

        for code, error in ((6, 'incompatible core protocol'), (3, 'open: Access is denied.')):
            with self.subTest(code=code):
                lock, directory, guard, board, programmer, _ = self.rescue_bench()
                failure = CliError(('info',), code, {'ok': False, 'error': error}, '', 'unexpected CLI result')
                with patch.object(PortSpec, 'resolve', return_value='COM10'), \
                        patch.object(boards.CdcDevice, 'connect', side_effect=failure), \
                        self.assertRaisesRegex(bench_fw.FlashNotStarted, f'nothing was written.*{error}'):
                    self.recover_output(lock)
                self.assertEqual((programmer.calls, board.resets, guard.is_file()), ([], 0, True))
                shutil.rmtree(directory)

    def test_recover_needs_no_rescue_when_the_board_answers_and_no_probe_changes_an_unchanged_board(self):
        lock, _, guard, board, programmer, restores = self.rescue_bench()
        record = hil.read_json(guard)
        write_json(guard, dict(record, mutated=False))
        with patch.object(hil, 'board_unchanged', side_effect=RuntimeError('no answer')), \
                self.assertRaisesRegex(RuntimeError, 'no answer'):
            self.recover_output(lock)
        self.assertEqual(programmer.calls, [])
        write_json(guard, record)
        board.resets = 1
        self.recover_output(lock)
        self.assertEqual((programmer.calls, restores[-1]), ([], 1))

    def test_a_failed_fixture_route_goes_on_to_the_rescue(self):
        lock, _, _, board, _, _ = self.rescue_bench()
        with patch.object(boards, 'h723_reach_dfu', side_effect=RuntimeError('fixture absent')):
            output = self.recover_output(lock)
        self.assertEqual(board.resets, 1, output)
        self.assertIn('fixture absent', output)

    def test_a_failed_fixture_in_a_run_stays_in_its_report(self):
        run, report = self.recovery_case_run()
        with patch.object(hil, 'restore_board') as restore, redirect_stdout(io.StringIO()), \
                patch.object(boards, 'h723_reach_dfu', side_effect=RuntimeError('fixture absent')):
            run.restore()
        restore.assert_called_once()
        self.assertIn('fixture absent', report['restore']['fixture_error'])
        self.assertIn('fixture absent', (self.run / 'runner.log').read_text(encoding='utf-8'))
        self.assertEqual((report['errors'], run.guard.exists()), ([], False))

    def test_no_probe_leaves_the_record_and_names_the_wiring(self):
        lock, _, guard, _, programmer, _ = self.rescue_bench()
        programmer.targets = []
        with self.assertRaisesRegex(boards.swd.ProbeNotFound, "SWDIO, SWCLK and GND to 'h723'"):
            self.recover_output(lock)
        self.assertTrue(guard.is_file())

    def silent_run(self, connect):
        run, report = self.restore_run(mutated=True)
        run.kind, run.flash = 'h723', Mock()
        run.device.connect.side_effect = connect
        return run, report

    def test_a_silent_h723_is_dumped_before_the_restore(self):
        from bench.tests.fake_swd import FakeProgrammer, FakeTarget

        order = []
        programmer = FakeProgrammer(FakeTarget('h723', self.H723_UID))
        programmer.on_call = lambda _arguments: order.append('swd')
        run, report = self.silent_run(CliError(('info',), None, None, '', 'CLI timed out'))
        with patch.dict(os.environ, private_locks(self.run)), redirect_stdout(io.StringIO()), \
                patch.object(boards.swd, 'open_probe', functools.partial(boards.swd.open_probe, run=programmer, sleep=Mock())), \
                patch.object(hil, 'restore_board', side_effect=lambda *_a, **_k: order.append('restore')):
            run.restore()
        self.assertEqual((order[0], order[-1], order.count('restore')), ('swd', 'restore', 1))
        self.assertEqual(report['dump']['file'], 'swd-dump.json')
        self.assertIn('PC 0x08020100', report['dump']['summary'])
        self.assertEqual(hil.read_json(self.run / 'swd-dump.json')['kind'], 'h723')
        self.assertEqual(report['errors'], [])

    def test_a_dump_that_fails_changes_nothing_and_a_board_that_answers_gets_none(self):
        busy = BenchLockError(self.run / 'bench-f411.lock', None, 'bench lock held')
        silent = CliError(('info',), 4, {'ok': False, 'error': 'no reply'}, '', 'unexpected CLI result')
        held = CliError(('info',), 3, {'ok': False, 'error': 'open: Access is denied.'}, '', 'unexpected CLI result')
        for connect, error, noted in ((silent, boards.swd.ProbeNotFound('no ST-Link reaches it'), True),
                                      (silent, busy, True), (None, None, False), (held, None, False),
                                      (silent, subprocess.TimeoutExpired('git', 10), True),
                                      (CliError(('info',), 6, None, '', 'incompatible protocol'), None, False)):
            with self.subTest(connect=connect, error=error):
                run, report = self.silent_run(connect)
                out = io.StringIO()
                with patch.object(boards.swd, 'open_probe', side_effect=error) as probe, \
                        patch.object(hil, 'restore_board') as restore, redirect_stdout(out):
                    run.restore()
                restore.assert_called_once()
                self.assertEqual((probe.called, 'no register dump' in out.getvalue()), (noted, noted))
                self.assertEqual((report['errors'], 'dump' in report), ([], False))

    @contextmanager
    def killed_wired_run(self, *, cdc=False, dfu=False, holds=True):
        """An H723 whose run was killed in a wired case that its confirmation let start. It is there as CDC or in ROM DFU,
        or it holds in its loader or not. Yields the record's path and the mocks of the fixture and of the restore."""
        self.confirmation = confirmed(bench_file(self.run, 'fixture'))
        lock, _, _, guard = self.h723_recovery_run()
        client = Mock()
        client.led_trace.side_effect = led(two_blinks if holds else lambda ms: 0)
        waits = iter(['USB1'] if dfu else [None, 'USB1'])
        with patch('bench.inventory.find_port', return_value='COM7' if cdc else None), patch.object(boards.time, 'sleep'), \
                patch.object(bench_fw, 'find_stm32_programmer'), \
                patch.object(bench_fw, 'h723_wait_dfu', side_effect=lambda *args, **kwargs: next(waits)), \
                patch('bench.fixture.open_fixture_for_reset') as opened, patch.object(hil, 'restore_board') as restore:
            opened.return_value.__enter__.return_value = client
            yield Namespace(guard=guard, opened=opened, restore=restore, lock=lock,
                            pulses=lambda: client.timed_reset_pulse.call_count)

    def recover_h723(self, typed=None):
        """`recover h723`, at a terminal where a person types `typed`, or without one."""
        with patch.object(hil, 'is_terminal', return_value=typed is not None), patch('sys.stdin', io.StringIO(typed)):
            return self.recover('h723')

    def test_a_recovery_over_usb_needs_no_confirmation_and_asks_nothing(self):
        for name, how in (('CDC', dict(cdc=True)), ('ROM DFU', dict(dfu=True)), ('no hold', dict(holds=False))):
            for typed in (None, ''):
                with self.subTest(name, typed=typed), self.killed_wired_run(**how) as bench:
                    confirm.withdraw('fixture')
                    code, out = self.recover_h723(typed)
                    self.assertEqual((code, bench.pulses(), bench.guard.exists()), (0, 0, False), out)
                    self.assertNotIn('Is it wired', out)
                shutil.rmtree(self.run / '20261214-000000-abcdef0')

    def test_a_recovery_pulses_only_with_a_valid_confirmation_or_a_yes_now(self):
        """The run was killed in a wired case; since then its confirmation has expired or was withdrawn (hw_tests/D-52)."""
        def expire():
            path = self.run / 'confirm-fixture.json'
            write_json(path, dict(hil.read_json(path), confirmed='2026-01-01T00:00:00+00:00', expires='2026-01-01T12:00:00+00:00'))

        for name, ends, typed, pulses in (
                ('valid', lambda: None, None, 2), ('expired, yes', expire, 'confirm\n', 2),
                ('withdrawn, yes', lambda: confirm.withdraw('fixture'), 'confirm\n', 2),
                ('expired, no', expire, 'skip\n', 0), ('expired, end of input', expire, '', 0),
                ('expired, no terminal', expire, None, 0),
                ('withdrawn, no terminal', lambda: confirm.withdraw('fixture'), None, 0)):
            with self.subTest(name), self.killed_wired_run() as bench:
                ends()
                bench.restore.side_effect = None if pulses else RuntimeError('no USB device')
                code, out = self.recover_h723(typed)
                # Without the pulse the restore still tries USB. If that fails the record stays, for the next try.
                bench.restore.assert_called_once()
                self.assertEqual((code, bench.pulses(), bench.guard.exists()), (0, 2, False) if pulses else (3, 0, True), out)
                self.assertEqual('for this recovery only. [confirm/skip]' in out, typed is not None)
                self.assertEqual('confirm the harness and recover again: python tools/hil.py confirm fixture' in out, not pulses)
                # The yes was for this recovery: no wired case may start with it.
                found = confirm.held_by(load_inventory(self.inventory.path, 'h723'))
                self.assertEqual(found, self.confirmation if name == 'valid' else None)
                bench.guard.unlink(missing_ok=True)
            shutil.rmtree(self.run / '20261214-000000-abcdef0')

    def test_a_recovery_from_a_cut_off_ota_case_needs_no_confirmation(self):
        """Its board comes back over USB, or still copies an image and shows no hold: nothing asks, and nothing pulses."""
        for name, how, answers in (('back over USB', dict(cdc=True), True), ('still copying', dict(holds=False), False)):
            with self.subTest(name), self.killed_wired_run(**how) as bench:
                record = hil.read_json(bench.guard)
                directory, read = Path(record['run']), boards.adapter('h723').read_image
                (directory / 'variant.bin').write_bytes(h723_image.description(bytes.fromhex('ef' * 32), b'0.3+b'))
                pair = hil.OtaPair(read(directory / 'normal.bin'), read(directory / 'variant.bin'))
                write_json(bench.guard, dict(record, ota_pair=pair.to_record()))
                confirm.withdraw('fixture')
                device = Mock()
                device.connect.side_effect = None if answers else AssertionError('no port')
                with patch.object(hil, 'device_for', return_value=device):
                    code, out = self.recover_h723('')  # at a terminal, where a question would find no answer
                self.assertEqual((code, bench.pulses(), bench.guard.exists()), (0, 0, False), out)
                self.assertNotIn('Is it wired', out)
                device.connect.assert_called_once_with(timeout=45)
                self.assertEqual(bench.restore.call_args.kwargs['pair'], pair)
            shutil.rmtree(directory)

    def test_no_error_of_the_confirmations_stops_a_recovery(self):
        for error in (OSError('locked by another program'), ValueError('no lock path')):
            with self.subTest(error=error), self.killed_wired_run() as bench, \
                    patch.object(hil.wiring.confirm, 'held_by', side_effect=error):
                code, out = self.recover_h723()
                bench.restore.assert_called_once()  # it went on over USB
                self.assertEqual((code, bench.pulses()), (0, 0), out)
                self.assertIn(str(error), out)
            shutil.rmtree(self.run / '20261214-000000-abcdef0')

    def test_a_recovery_after_the_harness_changed_is_refused_as_before(self):
        with self.killed_wired_run() as bench:
            path = self.inventory.path
            path.write_text(path.read_text(encoding='utf-8').replace('wired = true', 'wired = false'), encoding='utf-8')
            code, out = self.recover_h723('confirm\n')
            self.assertEqual((code, bench.pulses(), bench.guard.exists()), (3, 0, True))
            self.assertIn('recovery requires the unchanged, unloaded inventory', out)
            bench.restore.assert_not_called()

    def test_h723_recover_refuses_changed_artifacts_and_keeps_the_record(self):
        lock, directory, _, guard = self.h723_recovery_run()
        for name in ('normal.bin', 'memory_map.json'):
            path = directory / name
            saved = path.read_bytes()
            path.write_bytes(saved + b' ')
            with self.subTest(name=name), patch.object(hil, 'restore_board') as restore:
                with self.assertRaisesRegex(ValueError, 'app or memory map'):
                    hil.recover_board('h723', lock)
                restore.assert_not_called()
                self.assertTrue(guard.is_file())
            path.write_bytes(saved)

    def test_h723_recover_gives_the_writer_the_recorded_digest(self):
        # The writer's own check must hold also if the check of the artifacts did not.
        lock, directory, _, guard = self.h723_recovery_run()
        recorded = hil.read_json(guard)['normal_bin_sha']
        with (directory / 'normal.bin').open('ab') as image:
            image.write(b' ')
        with patch.object(boards.WeActH723, 'check_artifacts'), patch.object(hil, 'restore_board') as restore, \
                redirect_stdout(io.StringIO()):
            hil.recover_board('h723', lock)
        writer = restore.call_args.args[1].flash
        self.assertEqual((writer.digests, writer.dfu.digests), ({'normal.bin': recorded},) * 2)

    def test_h723_recover_resets_a_held_board_only_after_a_change(self):
        lock, _, _, guard = self.h723_recovery_run()
        record = hil.read_json(guard)
        for mutated in (True, False):
            write_json(guard, dict(record, mutated=mutated))
            with self.subTest(mutated=mutated), patch.object(hil, 'restore_board') as restore, \
                    patch.object(boards, 'h723_reach_dfu', return_value=False) as reach_dfu, \
                    redirect_stdout(io.StringIO()):
                hil.recover_board('h723', lock)
                self.assertEqual(reach_dfu.called, mutated)
                self.assertIs(restore.call_args.args[1].flash.allow_existing_dfu, mutated)

    def test_h723_recover_waits_for_usb_before_the_fixture_after_a_cut_off_ota_case(self):
        """The loader may still copy an image: the port comes back by itself, and the fixture may be missing."""
        lock, _, _, guard = self.h723_recovery_run()
        record = hil.read_json(guard)
        for pair, answers in ((None, True), ('pair', True), ('pair', False)):
            done = []
            write_json(guard, record)  # a recovery that ended well has removed it
            device = Mock()
            device.connect.side_effect = lambda *, timeout, done=done, answers=answers: (
                done.append(('connect', timeout)) if answers else self.fail('no port'))
            with self.subTest(pair=pair, answers=answers), patch.object(hil, 'device_for', return_value=device), \
                    patch.object(hil, 'recorded_pair', return_value=pair), \
                    patch.object(boards, 'h723_reach_dfu', side_effect=lambda *_, done=done: done.append('fixture')), \
                    patch.object(hil, 'restore_board', side_effect=lambda *_, pair, done=done, **__: done.append(pair)), \
                    redirect_stdout(io.StringIO()):
                hil.recover_board('h723', lock)
                self.assertEqual(done, [*([('connect', 45)] if pair and answers else []), 'fixture', pair])

    def recover(self, *target):
        """The exit code of `hil.py recover` with the locks in the test's folder, and what it printed."""
        env = {LOCK_ENV: str(self.run / 'bench.lock'), 'DRIVELINK_H723_BENCH_LOCK': str(self.run / 'bench-h723.lock')}
        with redirect_stdout(io.StringIO()) as out, redirect_stderr(out), patch.dict(os.environ, env):
            return hil.main(['recover', *target]), out.getvalue()

    def test_recover_finds_the_boards_with_a_pending_record(self):
        s3, h723 = (recovery_path(self.run / 'bench.lock', kind) for kind in ('esp32s3', 'h723'))
        with BenchLock(self.run / 'bench.lock'):  # a run without a record is left alone
            self.assertEqual(self.recover(), (0, 's3, h723: no recovery is pending\n'))
        for records, target, restored in (([h723], (), ['h723']), ([s3], ('h723',), []),
                                          ([s3, h723], (), ['esp32s3', 'h723']), ([s3, h723], ('all',), ['esp32s3', 'h723']),
                                          ([s3, h723], ('s3',), ['esp32s3'])):
            for path in records:
                path.touch()
            with patch.object(hil, 'recover_board', return_value='Verified.') as board:
                code, out = self.recover(*target)
            self.assertEqual((code, [call.args[0] for call in board.call_args_list]), (0, restored))
            self.assertEqual('no recovery is pending' in out, not restored)
            for path in (s3, h723):
                path.unlink(missing_ok=True)
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            hil.main(['recover', '--lock-path', str(self.run / 'bench.lock')])

    def test_a_board_that_cannot_be_recovered_keeps_its_record_and_the_other_is_restored(self):
        lock, _, _, guard = self.h723_recovery_run()
        gone, s3 = self.run / '20261213-000000-abcdef0', recovery_path(self.run / 'bench.lock')
        write_json(s3, dict(run=str(gone)))
        with patch.object(hil, 'restore_board'):
            code, out = self.recover()
        self.assertEqual((code, s3.is_file(), guard.exists()), (3, True, False))
        self.assertIn(f'ERROR s3: the run folder {gone} is gone', out)
        self.assertIn('h723: Verified normal image', out)
        write_json(guard, {})
        with BenchLock(lock):  # a run holds the board
            code, out = self.recover('h723')
        self.assertEqual((code, guard.is_file()), (3, True))
        self.assertIn('held by pid', out)

    def test_restore_fails_closed_on_wrong_board(self):
        device = Mock()
        device.connect.return_value = {'device_id': 'wrong', 'firmware_version': '0.3.2'}
        flash = Mock()
        with self.assertRaisesRegex(RuntimeError, 'expected physical board'):
            hil.restore_board(device, flash, 0, Mock(), Snapshot('expected', [], [], []), {})
        flash.write.assert_not_called()

    def test_repairs_only_a_known_test_layout_and_retains_the_record(self):
        batch = self.run / 'normal-initial'
        batch.mkdir()
        path = batch / 'layout-recovery.json'
        snapshot = Snapshot('0123456789ab', [], [], [], [(112, 'temporary')])
        write_json(path, snapshot.to_json())
        device = Mock()
        with patch.object(hil, 'restore') as repair:
            with self.assertRaisesRegex(RuntimeError, 'wrong device ID'):
                hil.repair_test_layout(device, self.run, '998877665544')
            repair.assert_not_called()
            self.assertTrue(hil.repair_test_layout(device, self.run, snapshot.device_id))
            repair.assert_called_once_with(device, snapshot, allow_safe_mode=True, abort_capture=True)
        self.assertFalse(path.exists())
        self.assertTrue(path.with_suffix('.restored.json').exists())

    def test_only_the_recovery_cases_get_longer_to_clean_up_after_a_stop(self):
        for node, grace in (('test_h723_recovery.py::test_qual', 120), ('test_h723.py::test_h723_cdc', 30)):
            run = self.session_run('h723')
            with self.subTest(node=node), patch.object(hil, 'invoke', side_effect=RuntimeError('seen')) as invoke, \
                    self.assertRaisesRegex(RuntimeError, 'seen'):
                run.run_group('normal', [dict(id=node, image='normal', attempts=[])], f'batch-{grace}')
            self.assertEqual(invoke.call_args.kwargs['link'].grace, grace)

    def session_run(self, kind='esp32s3'):
        """A run that is ready for `run_group`."""
        run = self.new_run(kind=kind)
        run.lock = Mock(path=self.args.lock_path, info=Mock(token='owner'))
        run.inventory, run.cli, run.stack_file = self.inventory, self.run / 'cli', self.args.stack_baseline
        run.slot, run.images = 0, {'normal': Mock(elf_sha='a' * 64)}
        run.probes = {}
        run.flash = Mock()
        return run

    def test_batch_rerun_keeps_both_junit_files_and_verdicts(self):
        node = 'test_example.py::test_case'
        run = self.session_run()
        row = dict(id=node, attempts=[], reasons=[], duration_s=0, evidence=[])

        def fake_pytest(argv, logfile, **kwargs):
            destination = logfile.parent
            final = 'rerun' in destination.name
            (destination / 'junit.xml').touch()
            write_json(destination / 'session.json', {
                'results': {node: phases('passed' if final else 'failed')}, 'guard_errors': {}, 'waited': {node: 1.5}})
            write_json(destination / 'deferred.json', {'deferred': []})
            self.assertEqual(kwargs['env'][OWNER_ENV], 'owner')
            self.assertEqual(kwargs['env'][LOCK_ENV], str(self.args.lock_path))
            self.assertTrue(argv[-1].endswith(node))
            return 0 if final else 1

        with patch.object(hil, 'invoke', side_effect=fake_pytest):
            run.run_group('normal', [row], 'normal-initial')
            self.assertEqual(row['verdict'], 'fail')
            run.run_group('normal', [row], 'normal-rerun-1')
        run.flash.mark.assert_called_with(True)
        self.assertEqual(row['verdict'], 'pass-after-rerun')
        self.assertEqual([item['verdict'] for item in row['attempts']], ['fail', 'pass'])
        first = row['attempts'][0]
        self.assertEqual((first['started'], first['ended']), ('2027-01-15T08:00:00+00:00', '2027-01-15T08:00:03+00:00'))
        self.assertEqual((first['duration_s'], first['waiting_s']), (1.5, 1.5))  # a person's time doesn't count
        self.assertEqual(len(list(self.run.glob('*/junit.xml'))), 2)

    def test_stricter_stack_baseline_and_floor(self):
        require_baseline({'diag': 1500}, {'diag': 1756})
        with self.assertRaisesRegex(AssertionError, 'regression'):
            require_baseline({'diag': 1500}, {'diag': 1757})
        with self.assertRaisesRegex(AssertionError, '1024'):
            require_baseline({'diag': 1024}, {})

    def test_delegation_requires_the_live_owner_token_through_an_intermediate_process(self):
        env = {**os.environ, 'PYTHONPATH': str(hil.HOST_TEST), LOCK_ENV: str(self.args.lock_path)}
        script = 'from bench.lock import bench_lock_path, delegated_owner; delegated_owner(bench_lock_path())'
        # A Windows venv python.exe starts the real interpreter as its own child.
        launcher = f'import subprocess, sys; sys.exit(subprocess.call([sys.executable, "-c", {script!r}]))'
        with BenchLock(self.args.lock_path) as lock:
            token = env[OWNER_ENV] = lock.info.token
            matching = subprocess.run([sys.executable, '-c', script], env=env, capture_output=True)
            nested = subprocess.run([sys.executable, '-c', launcher], env=env, capture_output=True)
            env[OWNER_ENV] = 'mismatched'
            invalid = subprocess.run([sys.executable, '-c', script], env=env, capture_output=True)
        env[OWNER_ENV] = token
        released = subprocess.run([sys.executable, '-c', script], env=env, capture_output=True)
        self.assertEqual(matching.returncode, 0, matching.stderr)
        self.assertEqual(nested.returncode, 0, nested.stderr)
        self.assertNotEqual(invalid.returncode, 0)
        self.assertNotEqual(released.returncode, 0)

    def test_slot_flash_uses_the_exported_python_and_reports_a_refusal_before_the_port(self):
        table, app = self.run / 'partition-table.bin', self.run / 'normal.bin'
        table.write_bytes(b'table')
        app.write_bytes(b'app')
        flash = bench_fw.SlotFlash('COM99', self.inventory.main.device_id, table, self.run / 'flash.log')
        with BenchLock(self.args.lock_path) as lock:
            flash.lock = lock
            write_json(recovery_path(lock.path), dict(run=str(self.run), device_id='000000000000', slot=0,
                                                      partition_sha='0' * 64))
            env = {**os.environ, 'PATH': 'exported-idf-path'}
            with patch.object(bench_fw.toolchains, 'idf_env', return_value=env), \
                    patch.object(bench_fw.shutil, 'which', return_value=sys.executable) as which:
                with self.assertRaises(bench_fw.FlashNotStarted):
                    flash.write(0, bench_fw.AppImage(app, 'a' * 64, 'v', 'drivelink_v2'))
            which.assert_called_once_with('python', path='exported-idf-path')
            with patch.object(bench_fw.toolchains, 'idf_env', return_value=env), \
                    patch.object(bench_fw.shutil, 'which', return_value=None):
                with self.assertRaisesRegex(RuntimeError, 'ESP-IDF python not found'):
                    flash.write(0, bench_fw.AppImage(app, 'a' * 64, 'v', 'drivelink_v2'))
        log = (self.run / 'flash.log').read_text(encoding='utf-8')
        self.assertIn('REFUSED before opening the port', log)
        self.assertNotIn('requires the live bench lock', log)  # delegation itself passed

    def test_stub_reuse_needs_esptool_4_internals(self):
        class Loader4:
            sync_stub_detected = False

        bench_fw.require_stub_reuse('4.11.dev2', Loader4)
        with self.assertRaisesRegex(RuntimeError, 'esptool 4.x .* found 5.0.0'):
            bench_fw.require_stub_reuse('5.0.0', Loader4)
        with self.assertRaisesRegex(RuntimeError, 'found 4.9'):
            bench_fw.require_stub_reuse('4.9', object)

        # A refusal there is reported as NOT_STARTED, before detect_chip opens the port.
        with patch.object(bench_fw, 'prepare_slot_flash',
                          side_effect=RuntimeError('esptool 4.x ... found 5.0.0')),                 redirect_stdout(io.StringIO()) as out:
            self.assertEqual(bench_fw.slot_flash(['COM99']), bench_fw.NOT_STARTED)
        self.assertIn('REFUSED before opening the port', out.getvalue())

    def guarded(self, mutated=False):
        guard = self.run / 'bench-recovery.json'
        record = dict(command='recover demo', mutated=mutated, original_sha='b' * 64)
        write_json(guard, record)
        return guard, record

    def test_guarded_flash_records_a_possible_write_and_reverts_only_a_refusal(self):
        guard, record = self.guarded()
        flash = hil.GuardedFlash(Mock(), guard, record)
        flash.flash.write.side_effect = bench_fw.FlashNotStarted('refused')
        with self.assertRaises(bench_fw.FlashNotStarted):
            flash.write(0, Mock())
        self.assertFalse(hil.read_json(guard)['mutated'])
        flash.flash.write.side_effect = RuntimeError('esptool failed mid-write')
        with self.assertRaises(RuntimeError):
            flash.write(0, Mock())
        self.assertTrue(hil.read_json(guard)['mutated'])
        flash.flash.write.side_effect = bench_fw.FlashNotStarted('refused')
        with self.assertRaises(bench_fw.FlashNotStarted):
            flash.write(0, Mock())
        self.assertTrue(hil.read_json(guard)['mutated'])  # an earlier write still counts

    def test_guarded_flash_follows_the_slot_an_install_leaves(self):
        guard, record = self.guarded()
        record['slot'] = 0
        flash = hil.GuardedFlash(Mock(used='ota'), guard, record)
        flash.flash.write.return_value = 1
        self.assertEqual(flash.write(0, Mock()), 1)
        self.assertEqual(hil.read_json(guard)['slot'], 1)
        self.assertEqual(flash.used, 'ota')
        flash.flash.write.return_value = None  # the S3 writers and DFU keep the slot
        self.assertEqual(flash.write(1, Mock()), 1)
        self.assertEqual(hil.read_json(guard)['slot'], 1)

    def test_guarded_flash_keeps_the_record_after_a_failed_ota_upload(self):
        guard, record = self.guarded(False)
        record['slot'] = 0
        flash = hil.GuardedFlash(Mock(used=None), guard, record)
        flash.flash.write.side_effect = h723_ota.OtaFailed('upload did not finish')
        with self.assertRaises(h723_ota.OtaFailed):
            flash.write(0, Mock())
        saved = hil.read_json(guard)
        self.assertTrue(saved['mutated'])  # the board may be mid-install: recover must run
        self.assertEqual(saved['slot'], 0)  # the restore adopts whatever slot the board reports

    def test_switch_carries_the_new_slot_to_the_checks_and_the_report(self):
        run, report = self.switchable_run(Mock(used='ota'), active='b' * 64)
        run.slot = 0
        run.flash.write.return_value = 1
        run.switch('normal')
        self.assertEqual(run.slot, 1)
        self.assertEqual(report['boards']['main']['images'][0]['slot'], 1)
        self.assertEqual(report['boards']['main']['images'][0]['via'], 'ota')

    def test_the_recovery_cases_run_in_their_own_session_after_all_others(self):
        """They install updates, and the boot after one has less stack left (hw_tests/D-60)."""
        stack, recovery = 'test_loop_affinity.py::test_stacks', RECOVERY_CASE + 'test_h723_unconfirmed_rollback'
        for active, before_recovery in (('a', 'verify'), ('b', 'switch')):
            done = []
            run = self.new_run(kind='h723')
            run.images['normal'], run.active = Mock(elf_sha='a'), active
            run.switch = lambda mode, done=done: done.append('switch')
            run.verify = lambda mode, done=done: done.append('verify')

            def run_group(mode, rows, name, done=done, rerun=False):
                done.append((name, *(row['id'] for row in rows)))
                for row in rows:
                    row['verdict'] = 'pass' if 'rerun' in name else 'fail'

            run.run_group = run_group
            run.run_sessions([dict(id=node, image='normal', verdict='pending') for node in (recovery, stack)]
                             + [dict(id='test_h723.py::test_h723_cdc', image='normal', verdict='deferred')])
            self.assertEqual(done, ['switch', ('normal-initial', stack), 'verify', ('normal-rerun-1', stack),
                                    before_recovery, ('normal-recovery', recovery), 'verify',
                                    ('normal-recovery-rerun-1', recovery)])  # each session has a folder of its own

    def restore_run(self, mutated):
        report = {'errors': [], 'restore': {}, 'tests': []}
        run = self.new_run(report=report)
        run.guard, run.recovery = self.guarded(mutated)
        run.images['normal'] = Mock()
        run.slot, run.snapshot, run.device = 0, Mock(), Mock()
        run.inventory = load_inventory(bench_file(self.run, 'fixture'), 'h723')
        run.confirmation = confirmed(run.inventory.path)
        return run, report

    def recovery_case_run(self):
        """The restore of an H723 run that holds the fixture and ran a recovery case."""
        run, report = self.restore_run(mutated=True)
        run.kind, run.flash, run.fixture_lock = 'h723', Mock(), Mock()
        report['tests'] = [{'id': RECOVERY_CASE + 'test_h723_fixture_qual', 'verdict': 'pass'}]
        return run, report

    def test_h723_restore_does_not_reset_for_deferred_recovery(self):
        for recovery_verdict in ('deferred', 'pass'):
            with self.subTest(recovery_verdict=recovery_verdict):
                run, report = self.restore_run(mutated=True)
                run.kind, run.flash, run.fixture_lock = 'h723', Mock(), Mock()
                report['tests'] = [
                    {'id': 'test_fixture.py::test_fixture_pwm', 'verdict': 'pass'},
                    {'id': RECOVERY_CASE + 'test_h723_fixture_qual', 'verdict': recovery_verdict},
                ]
                with patch.object(hil, 'restore_board'), patch.object(boards, 'h723_reach_dfu') as reach_dfu:
                    run.restore()
                self.assertEqual(reach_dfu.called, recovery_verdict == 'pass')
                self.assertFalse(run.guard.exists())

    def test_h723_restore_resets_only_a_changed_board_of_a_recovery_run_with_the_fixture(self):
        recovery, measured = RECOVERY_CASE + 'test_h723_fixture_qual', 'test_fixture.py::test_fixture_pwm'
        for case_run, mutated, fixture_lock, withdrawn, reset in (
                (recovery, True, Mock(), False, True), (recovery, True, None, False, False),
                (measured, True, Mock(), False, False), (recovery, False, Mock(), False, False),
                (recovery, True, Mock(), True, True)):
            with self.subTest(case=case_run, mutated=mutated, fixture_lock=bool(fixture_lock), withdrawn=withdrawn):
                run, report = self.restore_run(mutated)
                if withdrawn:
                    confirm.withdraw('fixture')
                writer = Mock(allow_existing_dfu=None)
                run.kind, run.fixture_lock = 'h723', fixture_lock
                run.flash = hil.GuardedFlash(writer, run.guard, run.recovery)
                report['tests'] = [{'id': case_run, 'verdict': 'pass'}]
                with patch.object(hil, 'restore_board'), \
                        patch.object(boards, 'h723_reach_dfu', return_value=False) as reach_dfu:
                    run.restore()
                self.assertEqual(reach_dfu.called, reset)
                if reset:  # it asks just before the pulse whether the harness is still confirmed
                    self.assertIs(reach_dfu.call_args.args[3](), not withdrawn)
                # The writer inside the guard takes a board that is already in ROM DFU only after a change.
                self.assertIs(writer.allow_existing_dfu, mutated)

    def test_h723_restore_waits_for_usb_before_the_fixture_after_a_cut_off_ota_case(self):
        """As in a recovery: the loader may still copy an image, and then the port comes back by itself (hw_tests/D-83)."""
        for pair in ('pair', None):
            run, report = self.recovery_case_run()
            done = []
            run.device.connect.side_effect = lambda *, timeout, done=done: done.append(('connect', timeout))
            with self.subTest(pair=pair), patch.object(hil, 'recorded_pair', return_value=pair), \
                    patch.object(boards, 'h723_reach_dfu', side_effect=lambda *_, done=done: done.append('fixture')), \
                    patch.object(hil, 'restore_board', side_effect=lambda *_, pair, done=done, **__: done.append(pair)):
                run.restore()
                # The second connect asks whether the board is silent and needs a dump.
                self.assertEqual(done, [*([('connect', 45)] if pair else []), ('connect', 6), 'fixture', pair])

    def test_h723_recovery_images_are_built_only_for_a_pending_recovery_case(self):
        image = self.run / 'built.bin'
        image.write_bytes(h723_image.description(bytes.fromhex('cd' * 32)) + b'app')
        (self.run / 'drivelink_h723_loader.bin').write_bytes(b'loader')
        for verdict, modes in (('pending', ['off', *boards.WeActH723.recovery_images]), ('deferred', ['off'])):
            run = self.new_run(kind='h723')
            run.kind, run.inventory, run.device, run.lock = 'h723', Mock(), Mock(), Mock()
            rows = [dict(id='test_h723.py::test_h723_cdc', image='normal', verdict='pending'),
                    dict(id=RECOVERY_CASE + 'test_h723_fixture_qual', image='normal', verdict=verdict)]
            with self.subTest(verdict=verdict), patch.object(bench_fw, 'find_stm32_programmer'), \
                    patch.object(bench_fw, 'build_h723_app', return_value=Mock(path=image)) as build, redirect_stdout(io.StringIO()):
                flash, artifacts = run.prepare_flash(None, rows)
                self.assertEqual([call.args[1] for call in build.call_args_list], modes)
                self.assertEqual(flash.digests, {'normal.bin': artifacts['normal_bin_sha']})
                self.assertEqual(artifacts['loader_bin_sha'], hashlib.sha256(b'loader').hexdigest())  # for a rescue

    def h723_bench_run(self, build):
        """A run of an H723 that built both its images with `build`, on a board that runs `normal` in
        slot 0. OTA installs work. Yields the run, its board's OTA status and its device."""
        uid = '0123456789abcdef01234567'
        ota = dict(state=0, pending_confirm=False, capacity=917504, running_slot=0, boot_slot=0, elf_sha256='')

        def answer(op, *args, **kwargs):
            answers = {'ota-status': dict(ota), 'status': {'arm_state': 0},
                       'bench-crash': {'result': 1, 'detail': 9}}
            return answers[op]

        def install(device, path, elf_sha, *, log, check):
            ota.update(elf_sha256=elf_sha, running_slot=1 - ota['running_slot'], boot_slot=1 - ota['running_slot'])
            return ota['running_slot']

        device = Mock(side_effect=answer)
        device.connect.return_value = dict(device_id=uid, firmware_version='0.3', mcu_kind=3, board_id=4)
        run = self.new_run(kind='h723', report={'errors': [], 'boards': {'main': {'images': []}}})
        run.kind, run.device, run.verify, run.reboot = 'h723', device, Mock(), Mock()
        run.inventory = Mock()
        run.inventory.main.device_id = uid
        rows = [dict(id='test_h723.py::test_h723_cdc', image='normal', verdict='pending'),
                dict(id='test_core.py::test_smoke_core_safe_mode', image='bench', verdict='pending')]
        lock_path = self.run / 'bench-h723.lock'
        with patch.dict(os.environ, {'DRIVELINK_H723_BENCH_LOCK': str(lock_path)}), BenchLock(lock_path) as run.lock, \
                patch.object(bench_fw, 'find_stm32_programmer'), \
                patch.object(bench_fw, 'build_h723_app', side_effect=build), \
                patch.object(h723_ota, 'ota_update', side_effect=install), \
                patch.object(h723_ota.H723OtaFlash, 'reboot'), \
                patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'), \
                redirect_stdout(io.StringIO()):
            flash, artifacts = run.prepare_flash(None, rows)
            # All that a restore writes, and the loader that a rescue may need.
            self.assertEqual(set(artifacts), {'memory_map_sha', 'normal_bin_sha', 'loader_bin_sha'})
            run.guard, record = self.guarded()
            run.recovery = dict(record, slot=0, **artifacts)
            run.flash = hil.GuardedFlash(flash, run.guard, run.recovery)
            run.slot, run.active = 0, run.images['normal'].elf_sha
            ota['elf_sha256'] = run.active
            yield run, ota, device, uid

    def test_h723_bench_image_is_built_written_and_replaced_at_the_restore(self):
        modes = []

        def build(logfile, mode):
            modes.append((logfile.name, mode))
            path = self.run / f'built-{mode}.bin'
            path.write_bytes(h723_image.description(mode.encode().ljust(32, b'.')) + mode.encode())
            (self.run / 'drivelink_h723_loader.bin').write_bytes(b'loader')  # the build leaves it beside the app
            return Mock(path=path)

        with contextmanager(self.h723_bench_run)(build) as (run, ota, device, uid):
            self.assertEqual(modes, [('build-normal.log', 'off'), ('build-bench.log', 'crash')])
            run.switch('normal')
            self.assertEqual((run.slot, ota['running_slot']), (0, 0))
            run.switch('bench')
            self.assertEqual((run.slot, hil.read_json(run.guard)['slot']), (1, 1))
            self.assertEqual(ota['elf_sha256'], run.images['bench'].elf_sha)
            self.assertEqual([(row['mode'], row['flashed'], row['slot'], row.get('via'))
                              for row in run.report['boards']['main']['images']],
                             [('normal', False, 0, None), ('bench', True, 1, 'ota')])
            result = {}
            hil.restore_board(device, run.flash, run.slot, run.images['normal'], Snapshot(uid, [], [], []), result,
                              kind='h723')
            self.assertEqual((result['slot'], ota['elf_sha256']), (0, run.images['normal'].elf_sha))
            # Neither writer takes an image that changed since the build.
            run.active = None
            for name in ('bench', 'normal'):
                with (self.run / f'{name}.bin').open('ab') as stream:
                    stream.write(b' ')
                for writer in (run.flash, run.flash.flash.dfu):
                    with self.subTest(name=name), self.assertRaisesRegex(bench_fw.FlashNotStarted,
                                                                         f'{name}.bin differs'):
                        writer.write(0, run.images[name])
            self.assertEqual(ota['running_slot'], 0)

    def test_unchanged_board_clears_the_record_when_the_restore_write_cannot_start(self):
        run, report = self.restore_run(mutated=False)
        with patch.object(hil, 'restore_board', side_effect=bench_fw.FlashNotStarted('no esptool')), \
                patch.object(hil, 'board_unchanged') as unchanged:
            run.restore()
        unchanged.assert_called_once_with(run.device, run.snapshot, 0, 'b' * 64, 'esp32s3')
        self.assertFalse(run.guard.exists())
        self.assertTrue(report['restore']['unchanged_verified'])
        self.assertEqual(hil.overall(report), 'error')  # the restore itself still failed
        self.assertIn('unchanged', hil.draft_log({**report, 'verdict': 'error', 'boards': {}, 'stacks': {},
                                                  'run': RUN}, self.run))

    def test_changed_or_unverified_board_keeps_the_record(self):
        for mutated, check in ((True, None), (False, RuntimeError('layout differs'))):
            run, report = self.restore_run(mutated)
            with patch.object(hil, 'restore_board', side_effect=RuntimeError('flash failed')), \
                    patch.object(hil, 'board_unchanged', side_effect=check) as unchanged:
                run.restore()
            self.assertTrue(run.guard.exists())
            self.assertEqual(report['restore']['recovery'], 'recover demo')
            self.assertEqual(unchanged.called, not mutated)

    def test_interrupted_restore_keeps_the_record_and_reports_the_command(self):
        run, report = self.restore_run(mutated=False)
        with patch.object(hil, 'restore_board', side_effect=KeyboardInterrupt), \
                patch.object(hil, 'board_unchanged') as unchanged:
            with self.assertRaises(KeyboardInterrupt):
                run.restore()
        unchanged.assert_not_called()
        self.assertTrue(run.guard.exists())
        self.assertEqual(report['restore']['recovery'], 'recover demo')
        self.assertIn('restore interrupted', report['errors'])

    def test_restore_disarms_and_flashes_a_board_with_a_latched_fault(self):
        states = iter([1, 2, 2])

        class Board:
            calls = []

            def connect(self, timeout=20):
                return {'device_id': '0123456789ab', 'firmware_version': '0.3.2'}

            def __call__(self, op, *args, **kwargs):
                self.calls.append(op)
                if op == 'ota-status':
                    return dict(running_slot=0, boot_slot=0, state=0, pending_confirm=False, elf_sha256='b' * 64)
                if op == 'status':
                    return {'arm_state': next(states)}
                return {}

        board, flash = Board(), Mock()
        flash.write.side_effect = RuntimeError('stop after the write decision')
        with self.assertRaisesRegex(RuntimeError, 'stop after'):
            hil.restore_board(board, flash, 0, Mock(elf_sha='a' * 64),
                              Snapshot('0123456789ab', [], [], []), {}, recovery_root=self.run)
        self.assertIn('disarm', board.calls)
        flash.write.assert_called_once()

    def test_restore_refuses_to_flash_a_board_that_stays_armed(self):
        board = Mock()
        board.connect.return_value = {'device_id': '0123456789ab', 'firmware_version': '0.3.2'}

        def call(op, *args, **kwargs):
            if op == 'ota-status':
                return dict(running_slot=0, boot_slot=0, state=0, pending_confirm=False, elf_sha256='b' * 64)
            return {'arm_state': 1} if op == 'status' else {}

        board.side_effect = call
        flash = Mock()
        with patch.object(hil, 'wait_until', side_effect=AssertionError('timed out')):
            with self.assertRaisesRegex(RuntimeError, 'not disarmed'):
                hil.restore_board(board, flash, 0, Mock(elf_sha='a' * 64),
                                  Snapshot('0123456789ab', [], [], []), {}, recovery_root=self.run)
        flash.write.assert_not_called()

    def test_status_all_reads_each_connected_board_and_prints_its_note(self):
        text = self.inventory.path.read_text(encoding='utf-8').replace(
            '\n[boards.aux]\n', '\n[boards.aux]\nnote = "left on the 100 kHz image"\n')
        answers = {'status': {'arm_state': 0, 'flags': 8}, 'ota-status': {'running_slot': 1, 'pending_confirm': True},
                   'instances': [{'type': 5, 'instance': 0, 'label': 'control'}, {'type': 33, 'instance': 0, 'label': 'left'}]}
        board = Mock(side_effect=lambda op: answers[op])
        board.connect.return_value = dict(
            device_id='02444c010203', firmware_version='0.3.2', image='esp32s3-r8-xip', build_id='ab12', protocol_version=15,
            flags=5, loops=[{'name': 'control', 'rate_hz': 1000}])
        ports = {'main': 'COM3', 'f411': 'COM13', 'aux-console': 'COM5'}
        with patch.object(hil, 'device_for', return_value=board), patch.object(hil, 'require_recovered'):
            out = self.status_all(text, lambda resolve: ports.get(resolve.__self__.role), cli=('cli', {}),
                                  console='x\naux boot board=blackpill transport=i2c\n')
        self.assertEqual({call.args[0] for call in board.call_args_list}, {'status', 'ota-status', 'instances'})  # reads only
        for line in ('main (esp32s3): COM3', 'esp32s3-r8-xip 0.3.2, build ab12, protocol v15, slot 1',
                     'disarmed, pending reboot, unsaved settings, update waits for confirmation',
                     'loops: control 1000 Hz; modules: 33:0 left', 'last passed, core: never', 'h723: absent', 'f411: COM13',
                     'board=blackpill transport=i2c', 'aux (s3-aux): COM5', 'note: left on the 100 kHz image', 'fixture: absent'):
            self.assertIn(line, out)

    def status_all(self, text, connected_port, *, cli=None, console=''):
        path = self.run / 'bench.toml'
        path.write_text(text, encoding='utf-8')
        out = io.StringIO()
        with patch.object(hil, 'connected_port', side_effect=connected_port), \
                patch.object(hil, 'board_lock_path', side_effect=lambda kind, _path=None: self.run / f'{kind}.lock'), \
                patch.object(hil, 'collect', return_value=[case('test_core.py::test_a')]), \
                patch.object(hil, 'resource_lock_path', side_effect=lambda name: self.run / f'{name}.lock'), \
                patch.object(hil, 'cli_defaults', side_effect=[cli or ValueError('host CLI missing')] * 9), \
                patch.object(hil, 'capture', return_value=console), redirect_stdout(out):
            self.assertEqual(hil.main(['status', '--all', '--inventory', str(path)]), 0)
        return out.getvalue()

    def test_status_all_with_an_f411_aux_or_the_h723_listed_first(self):
        example = self.inventory.path.read_text(encoding='utf-8')
        console = 'console = { usb_serial = "5A7B000002", role = "aux-console" }\n# board = "f411"\n'
        self.assertIn(console, example)
        f411_aux = example.replace(console, 'board = "f411"\npeer_console = { usb_serial = "5A7B000002" }\npeer_node = 0x28\n')
        start, end = example.index('[boards.h723]'), example.index('[boards.f411]')
        h723_first = example[:start] + example[end:]
        h723_first = h723_first.replace('[boards.main]', example[start:end] + '[boards.main]', 1)
        for text, lines in ((f411_aux, ('aux: the f411 entry', 'aux peer (s3-aux): COM9')),
                            (h723_first, ('aux (s3-aux): COM9',))):
            with self.subTest(lines):
                out = self.status_all(text, lambda resolve: 'COM9' if 'aux' in resolve.__self__.role else None)
                for line in (*lines, 'fixture: absent'):
                    self.assertIn(line, out)

    def test_status_all_reports_a_busy_or_unreadable_board_and_goes_on(self):
        def connected(resolve):
            if resolve.__self__.role == 'aux-console':
                raise AssertionError('USB serial number matches multiple ports')
            return 'COM3'

        example = self.inventory.path.read_text(encoding='utf-8')
        with BenchLock(self.run / 'esp32s3.lock'):
            out = self.status_all(example, connected)
        for line in ('busy: ', 'not read: host CLI missing', 'its console sent no boot line',
                     'not read: USB serial number matches multiple ports', 'connected; it reports nothing here'):
            self.assertIn(line, out)
        self.assertIn('not read: hil: no Qt', self.status_all(example, connected, cli=SystemExit('hil: no Qt')))
        with BenchLock(self.run / 'aux-peer.lock'):  # aux_hil_bench.py is reading the F411's console
            self.assertIn('busy: ', self.status_all(example, connected))
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            hil.main(['status', 'h723', '--all'])

    def test_an_explicit_port_that_does_not_exist_is_not_connected(self):
        listing = Mock(comports=Mock(return_value=[Mock(device='COM3')]))
        with patch.dict(sys.modules, {'serial': Mock(), 'serial.tools': Mock(), 'serial.tools.list_ports': listing}):
            self.assertEqual(hil.connected_port(lambda: 'com3'), 'com3')
            self.assertIsNone(hil.connected_port(lambda: 'COM99'))
            self.assertIsNone(hil.connected_port(Mock(side_effect=RuntimeError('absent'))))

    def test_run_folders_sit_beside_the_shared_lock(self):
        self.assertEqual(hil.runs_root(self.args.lock_path), self.run)
        self.assertEqual(hil.run_directory('20261208-000000-abcdef0', self.args.lock_path),
                         (self.run / '20261208-000000-abcdef0').resolve())

    def test_wsl_run_holds_shared_lock_for_entire_lend(self):
        with patch.dict(os.environ, {LOCK_ENV: str(self.args.lock_path)}):
            def lending(ctx, command, *, lock_path):
                self.assertEqual(command, ['fake-command'])
                self.assertEqual(lock_path, self.args.lock_path.resolve())
                held = BenchLock(bench_lock_path()).path.read_text(encoding='utf-8')
                self.assertIn(os.environ[OWNER_ENV], held)  # the lent command may use the bench
                with self.assertRaises(BenchLockError):
                    BenchLock(bench_lock_path()).acquire()
                return 0
            with patch.object(wsl_serial, 'cmd_run', side_effect=lending) as mocked:
                self.assertEqual(wsl_serial.main(['run', 'fake-command']), 0)
                with BenchLock(self.args.lock_path):
                    self.assertEqual(wsl_serial.main(['run', 'fake-command']), wsl_serial.REFUSED)
                mocked.assert_called_once()
        self.assertFalse(self.args.lock_path.exists())
    def test_a_target_is_a_known_name_or_a_main_of_the_inventory(self):
        path = self.inventory.path
        for target, kind in ((None, 'esp32s3'), ('s3', 'esp32s3'), ('h723', 'h723')):
            self.assertEqual(hil.runner_kind(target, self.run / 'absent.toml'), kind)  # these need no inventory
        self.assertEqual(hil.runner_kind('main', path), 'esp32s3')
        with self.assertRaisesRegex(ValueError, 'bench_fw.py f411'):
            hil.runner_kind('f411', path)
        with self.assertRaisesRegex(ValueError, "no bench board 'nightly'"):
            hil.runner_kind('nightly', path)
        with self.assertRaisesRegex(ValueError, 'one board'):
            hil.selected_kind(Namespace(command='recover', target='all', inventory=path))

    def test_an_image_that_only_left_out_cases_need_is_not_built(self):
        cases = [case('test_core.py::test_core'), case('test_uart_comm.py::test_uart_comm', image='hil-app', full_only=True)]
        (self.run / 'cli.exe').touch()
        for group, images in (('core', {'normal'}), ('everything', {'normal', 'hil-app'})):
            with self.subTest(group), fake_bench(self.run, None, {'elf_sha256': 'n' * 64, 'running_slot': 0}, build=None,
                                                 image=None, pytest=None), \
                    patch.object(boards.Esp32S3, 'build', side_effect=RuntimeError('no build here')) as build, \
                    BenchLock(self.args.lock_path) as lock:
                run = self.new_run(group, cases=cases)
                with self.assertRaisesRegex(RuntimeError, 'no build here'):
                    run.execute(lock)
                self.assertEqual(build.call_args.args[-2], images)
        self.assertEqual([row['reasons'] for row in run.report['tests']], [[], []])

    def test_everything_builds_normal_on_r8_xip_then_runs_the_marked_cases_on_generic(self):
        cases = [case(f'test_{name}.py::test_{name}', image=image, full_only=image == 'hil-app', generic=image == 'normal')
                 for name, image in (('core', 'normal'), ('ota', 'normal'), ('stall', 'bench'), ('uart_comm', 'hil-app'))]
        (self.run / 'cli.exe').touch()
        builds, groups, flashed, pairs = [], [], [], []
        sha = {name: name[0] * 64 for name in boards.Esp32S3.images}

        def fake_build(mode, logfile, image=None):
            builds.append((logfile.name, mode, image))
            return hil.bench_fw.AppImage(self.run / 'x.bin', 'x' * 64, 'v', 'drivelink_v2')

        def fake_image(path):
            name = Path(path).stem
            if name.startswith('ota-candidate'):
                return hil.bench_fw.AppImage(Path(path), 'c' * 64, 'f9-candidate', 'drivelink_v2')
            return hil.bench_fw.AppImage(Path(path), sha[name], 'v', 'drivelink_v2')

        def fake_pytest(argv, logfile, **kwargs):
            dest = logfile.parent
            nodes = [Path(arg).name for arg in argv if arg.endswith(tuple(c['nodeid'] for c in cases))]
            left = hil.read_json(recovery_path(self.args.lock_path))['ota_pair']
            pairs.append(left and tuple(left[name]['elf_sha'][0] for name in ('baseline', 'candidate')))
            if dest.name == 'generic-initial':  # fails once on generic, then passes on the rerun
                groups.append((dest.name, argv[argv.index('--image') + 1], argv[argv.index('--firmware') + 1],
                               argv[argv.index('--image-sha') + 1][0], '--ota-baseline' in argv, nodes))
                (dest / 'junit.xml').touch()
                write_json(dest / 'session.json', {'results': {n: phases('failed') for n in nodes}, 'guard_errors': {}})
                write_json(dest / 'deferred.json', {'deferred': []})
                return 1
            groups.append((dest.name, argv[argv.index('--image') + 1],
                           argv[argv.index('--firmware') + 1] if '--firmware' in argv else None,
                           argv[argv.index('--image-sha') + 1][0], '--ota-baseline' in argv, nodes))
            (dest / 'junit.xml').touch()
            write_json(dest / 'session.json', {'results': {node: phases() for node in nodes}, 'guard_errors': {}})
            write_json(dest / 'deferred.json', {'deferred': []})
            return 0

        board = {'elf_sha256': 'n' * 64, 'running_slot': 0}
        flash = Mock()

        def write(slot, image):
            flashed.append(image.elf_sha[0])
            board['elf_sha256'] = image.elf_sha
        flash.write.side_effect = write
        with fake_bench(self.run, None, board, build=fake_build, image=fake_image, pytest=fake_pytest) as fakes, \
                patch.object(hil, 'open_ready', return_value=(Mock(), None)), \
                patch.object(hil.bench_fw, 'SlotFlash', return_value=flash), \
                BenchLock(self.args.lock_path) as lock:
            runner = self.new_run(cases=cases)
            runner.execute(lock)
        # The recovery record names the r8-xip normal build, and the OTA pair only while its case runs.
        self.assertEqual(runner.recovery['normal_sha'], sha['normal'])
        self.assertEqual(pairs, [('n', 'c'), None, None, ('g', 'c'), None, ('g', 'c')])
        self.assertTrue(runner.recovery['command'].endswith(f'recover s3 --lock-path {self.args.lock_path}'))
        # normal and bench are r8-xip builds, generic is the normal firmware on the generic image.
        self.assertEqual(builds, [('build-normal.log', 'normal', 'r8-xip'), ('build-bench.log', 'bench', 'r8-xip'),
                                  ('build-hil-app.log', 'hil-app', None),
                                  ('build-generic.log', 'normal', 'generic'),
                                  ('build-ota-candidate.log', 'ota-image', 'r8-xip'),
                                  ('build-ota-candidate-generic.log', 'ota-image', 'generic')])
        self.assertIn((hil.bench_fw.partition_table('r8-xip'), 'partition-table.bin'), fakes.copies)
        # The full suite on r8-xip, then the cases marked for it on generic, OTA with a pair of its own.
        self.assertEqual(groups, [
            ('normal-initial', 'normal', 'r8-xip', 'n', True, ['test_core.py::test_core', 'test_ota.py::test_ota']),
            ('bench-initial', 'bench', 'r8-xip', 'b', False, ['test_stall.py::test_stall']),
            ('hil-app-initial', 'hil-app', None, 'h', False, ['test_uart_comm.py::test_uart_comm']),
            ('generic-initial', 'normal', 'generic', 'g', True, ['test_core.py::test_core', 'test_ota.py::test_ota']),
            ('generic-rerun-1', 'normal', 'generic', 'g', False, ['test_core.py::test_core']),
            ('generic-rerun-2', 'normal', 'generic', 'g', True, ['test_ota.py::test_ota']),
        ])
        self.assertNotIn('r2-xip', [group[2] for group in groups])
        self.assertEqual(flashed, ['b', 'h', 'g'])
        self.assertEqual([(row['id'], row['image'], row['verdict']) for row in runner.report['tests']], [
            ('test_core.py::test_core', 'normal', 'pass'),
            ('test_core.py::test_core', 'generic', 'pass-after-rerun'),
            ('test_ota.py::test_ota', 'normal', 'pass'), ('test_ota.py::test_ota', 'generic', 'pass-after-rerun'),
            ('test_stall.py::test_stall', 'bench', 'pass'), ('test_uart_comm.py::test_uart_comm', 'hil-app', 'pass'),
        ])
        self.assertEqual([image['mode'] for image in runner.report['boards']['main']['images']],
                         ['normal', 'bench', 'hil-app', 'generic'])
        # The board goes back to the r8-xip normal image.
        self.assertEqual(fakes.restore.call_args.args[3].elf_sha, sha['normal'])

    def test_long_reaches_pytest_and_the_report(self):
        for given in (False, True):
            with self.subTest(long=given), tempfile.TemporaryDirectory() as folder:
                run, seen = Path(folder).resolve() / 'demo', []
                run.mkdir()
                self.args = run_args(run, self.inventory.path, long=given)
                runner = hil.Run(self.args, run, empty_report(), by_groups('esp32s3', ('clock',)))
                runner.lock, runner.cli, runner.stack_file, runner.slot, runner.flash = Mock(), 'cli', 'baseline', 0, Mock()
                runner.probes = {}
                runner.images = {'normal': Mock(elf_sha='a' * 64)}
                with patch.object(hil, 'invoke', side_effect=lambda argv, *_, seen=seen, **__: seen.append(argv) or 1), \
                        self.assertRaisesRegex(RuntimeError, 'infrastructure failed'):
                    runner.inventory = self.inventory
                    runner.run_group('normal', [dict(id='test_time.py::test_time', image='normal', verdict='pending')], 'clock')
                self.assertEqual('--long' in seen[0], given)
        report = dict(RUN, target='h723', groups=['clock'])
        self.assertEqual(hil.asked_for(report), 'h723 clock')
        self.assertEqual(hil.asked_for(dict(report, filters=dict(report['filters'], long=True))), 'h723 clock --long')

    def test_harness_firmware_choices_are_the_s3_images(self):
        import ast
        import s3_images
        tree = ast.parse((hil.HIL / 'conftest.py').read_text(encoding='utf-8'))
        value = next(node.value for node in tree.body if isinstance(node, ast.Assign)
                     and any(getattr(t, 'id', None) == 'VALID_FIRMWARE' for t in node.targets))
        self.assertEqual(set(ast.literal_eval(value)), set(s3_images.IMAGES))
        self.assertEqual({build.firmware for build in boards.Esp32S3.images.values() if build.firmware}, {'r8-xip', 'generic'})


if __name__ == '__main__':
    unittest.main()
