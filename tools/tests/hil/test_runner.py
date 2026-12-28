"""Hardware-free tests for A3 selection, flash safety, retry and evidence."""
from argparse import Namespace
from contextlib import contextmanager, redirect_stderr, redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zlib

sys.path[:0] = [str(Path(__file__).resolve().parents[2]), str(Path(__file__).resolve().parents[1])]
import hil
import bench_fw
import h723_image
import h723_ota
import wsl_serial
from bench import Snapshot, boards, load_inventory, write_json
from bench.lock import (LOCK_ENV, OWNER_ENV, BenchLock, BenchLockError, bench_lock_path,
                        board_lock_path, recovery_path)
from bench.ota_return import is_home
from bench.safety import checked_board
from bench.stacks import require_baseline
from bench.tests.fakes import OtaBoard
from ota_fixture import ota_fixture

RECOVERY_CASE = boards.WeActH723.recovery_cases


def ota_bytes(seq, state=2):
    data = bytearray(b'\xff' * 8192)
    head = struct.pack('<I', seq)
    struct.pack_into('<I20xII', data, 0, seq, state, zlib.crc32(head, 0xffffffff))
    return bytes(data)


class HilTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.run = Path(temp.name).resolve() / 'demo'  # Windows runners' TEMP is an 8.3 short name
        self.run.mkdir()
        self.inventory = load_inventory(hil.ROOT / 'docs/bench.example.toml')
        self.args = Namespace(suite='bare', inventory=self.inventory.path, only=None,
                              lock_path=self.run / 'bench.lock', stack_baseline=hil.HIL / 'stack_baseline.json')

    @contextmanager
    def fake_bench(self, fixture_port, ota, *, build, image, pytest):
        """A main board on COM99 that reports `ota`, with fake builds and pytest runs: yields the files
        copied (`copies`) and the restore's mock (`restore`)."""
        copies = []

        def copy(src, dst):
            copies.append((Path(src), Path(dst).name))
            Path(dst).write_bytes(b'stub')

        with patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': fixture_port}), \
                patch.object(hil, 'cli_defaults', return_value=(self.run / 'cli.exe', {})), \
                patch.object(boards, 'Device'), \
                patch.object(hil, 'checked_board', side_effect=lambda *a: ({'device_id': '02444c010203', 'loops': []},
                                                                           [], dict(ota))), \
                patch.object(hil, 'snapshot_board', return_value=Snapshot('02444c010203', [], [], [])), \
                patch.object(hil, 'verify_snapshot'), \
                patch.object(hil, 'stack_reference'), \
                patch.object(hil.bench_fw, 'build_app', side_effect=build), \
                patch.object(hil.bench_fw, 'app_image', side_effect=image), \
                patch.object(hil.shutil, 'copyfile', side_effect=copy), \
                patch.object(hil, 'file_sha', return_value='0' * 64), \
                patch.object(hil, 'invoke', side_effect=pytest), \
                patch.object(hil, 'restore_board') as restore:
            yield Namespace(copies=copies, restore=restore)

    def test_collected_cases_match_real_suite_and_only_expression(self):
        cases = hil.collect(self.run, 'test_uart_comm')
        self.assertEqual(len(cases), 22)
        self.assertTrue(all(hil.selected(case, 'nightly') for case in cases))
        self.assertFalse(any(hil.selected(case, 'bare-bench') for case in cases))

    def test_h723_reporting_is_independent_of_s3_lock_and_recovery(self):
        self.args.board = 'h723'
        self.args.ci_result = self.run / 'receipt.json'
        self.args.lock_path = None
        case = dict(nodeid='test_h723.py::test_h723_cdc', needs=('bare',), image='normal', drives=(),
                    targets=('bench',), boards=('h723',), checklist=(), pool=None)
        s3 = self.run / 'bench.lock'
        with patch.dict(os.environ, {LOCK_ENV: str(s3), 'DRIVELINK_H723_BENCH_LOCK': ''}):
            h723 = board_lock_path('h723')
            recovery_path(s3).touch()
            with BenchLock(s3), patch.object(hil, 'collect', return_value=[case]), \
                    patch.object(hil, 'available_ports', return_value={'main': None}):
                self.assertNotEqual(s3, h723)
                with BenchLock(h723):
                    self.assertEqual(hil.run(self.args), 0)
                    self.assertEqual(hil.read_json(self.args.ci_result), {'status': 'busy'})
                self.assertEqual(hil.run(self.args), 2)
                report = hil.read_json(Path(hil.read_json(self.args.ci_result)['report_dir']) / 'report.json')
                self.assertEqual(report['run']['board_kind'], 'h723')
                self.assertEqual(report['tests'][0]['verdict'], 'deferred')
                recovery_path(h723, 'h723').touch()
                self.assertEqual(hil.run(self.args), 3)
        self.assertTrue(recovery_path(s3).is_file())
        self.assertTrue(recovery_path(h723, 'h723').is_file())

    def test_h723_recover_double_nrst_reaches_rom_dfu_only_for_a_holding_loader(self):
        from bench.inventory import PortUnavailable

        def led(pattern):
            """A fake `led_trace`: 5 ms samples of `pattern(ms)` until `until` stops it or time runs out."""
            def trace(pin, duration_s, *, until=None):
                self.assertEqual(pin, 26)
                samples = []
                for ms in range(0, int(duration_s * 1000), 5):
                    samples.append((ms * 1000, pattern(ms)))
                    if until is not None and until(samples):
                        break
                return samples
            return trace

        def two_blinks(ms):  # the loader's no-valid-app hold: 2 x 150/150 ms, then 1100 ms off
            phase = ms % 1700
            return 1 if phase < 600 and phase % 300 < 150 else 0

        def install(ms):
            return 1 if ms % 500 < 400 else 0

        fixture = Mock(reset_targets={'h723': 2}, led_pin=26)
        fixture.reset_target_for.return_value = 2
        inventory = Mock(fixture=fixture)
        inventory.main.kind, inventory.main.device_id = 'h723', '13003B000251353036343835'
        inventory.main.protocol.resolve.side_effect = PortUnavailable('absent')
        client = Mock()
        opened = Mock()
        opened.return_value.__enter__ = Mock(return_value=client)
        opened.return_value.__exit__ = Mock(return_value=False)
        log = self.run / 'recovery-flash.log'
        with patch.dict(os.environ, {'DRIVELINK_H723_BENCH_LOCK': ''}), redirect_stdout(io.StringIO()):
            lock = Mock(path=board_lock_path('h723'))
            client.led_trace.side_effect = led(two_blinks)
            with patch.object(bench_fw, 'h723_wait_dfu', side_effect=[None, 'USB1']) as wait:
                self.assertTrue(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened,
                                                   programmer='cli', sleep=Mock()))
            opened.assert_called_once_with(inventory, 'h723')
            self.assertEqual(client.timed_reset_pulse.call_count, 2)
            self.assertEqual([call.kwargs['timeout'] for call in wait.call_args_list], [0, 10])
            self.assertLess(client.led_trace.call_args.args[1], 60)

            # Still installing (or restarting, or rolling back): no blink code on the LED, so no pulse.
            client.reset_mock()
            client.led_trace.side_effect = led(install)
            with patch.object(bench_fw, 'h723_wait_dfu', return_value=None):
                self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened,
                                                    programmer='cli', sleep=Mock(), hold_wait_s=10))
            client.timed_reset_pulse.assert_not_called()

            # The loader holds but never opened the window: the run stops with the hold guidance.
            client.led_trace.side_effect = led(two_blinks)
            with patch.object(bench_fw, 'h723_wait_dfu', return_value=None), \
                    self.assertRaisesRegex(RuntimeError, 'did not bring the H723 into ROM DFU.*K1'):
                boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened, programmer='cli', sleep=Mock())

            # Already in DFU, a CDC port that answers, no NRST binding or another lock: no fixture at all.
            opened.reset_mock()
            with patch.object(bench_fw, 'h723_wait_dfu', return_value='USB1'):
                self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened, programmer='cli'))
            inventory.main.protocol.resolve.side_effect = None
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened, programmer='cli'))
            fixture.reset_targets = {}
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened, programmer='cli'))
            fixture.reset_targets = {'h723': 2}
            fixture.led_pin = None
            self.assertFalse(boards.h723_reach_dfu(inventory, lock, log, open_fixture=opened, programmer='cli'))
            fixture.led_pin = 26
            self.assertFalse(boards.h723_reach_dfu(inventory, Mock(path=self.run / 'other.lock'), log,
                                                open_fixture=opened, programmer='cli'))
            opened.assert_not_called()

    def test_h723_selects_bare_cases_and_uses_h723_affected_paths(self):
        cases = hil.collect(self.run, None)
        bare = {'test_conformance.py::test_conformance_pinless', 'test_h723.py::test_h723_cdc',
                'test_h723.py::test_h723_time[idle]', 'test_h723.py::test_h723_time[traffic]',
                'test_h723.py::test_h723_stack', 'test_h723_pins.py::test_h723_motor_no_motor',
                'test_h723_pins.py::test_h723_shared_timer', 'test_core.py::test_smoke_safety_firmware'}
        bench = {'test_h723.py::test_h723_stack_bench', 'test_core.py::test_smoke_core_safe_mode',
                 'test_core.py::test_smoke_safety_bench', 'test_core.py::test_smoke_safety_wdt',
                 'test_core.py::test_loop_attribution'}
        for suite, expected in (('bare', bare), ('bare-bench', bare | bench)):
            self.assertEqual({case['nodeid'] for case in cases if hil.selected(case, suite, 'h723')}, expected)
        fixture_cases = {case['nodeid'] for case in cases if hil.selected(case, 'fixture', 'h723')}
        self.assertEqual(len(fixture_cases), 9)
        self.assertTrue(all(n.startswith('test_h723_fixture.py::') for n in fixture_cases))
        selected = {case['nodeid'] for case in cases if hil.selected(case, 'nightly', 'h723')}
        self.assertEqual(selected, bare | bench | fixture_cases)
        recovery = {case['nodeid'] for case in cases if hil.selected(case, 'recovery', 'h723')}
        self.assertEqual(len([n for n in recovery if n.startswith('test_h723_recovery.py::')]), 15)
        self.assertEqual({n for n in recovery if not n.startswith('test_h723_recovery.py::')}, bare | bench)
        combined = {case['nodeid'] for case in cases if hil.selected(case, 'nightly-recovery', 'h723')}
        self.assertEqual(combined, recovery | fixture_cases)
        self.assertFalse(any(hil.selected(case, 'recovery', 'esp32s3') for case in cases))
        recovery_change = 'firmware/targets/stm32h723/bootloader/main.cpp'
        selection = hil.select_affected('origin/main', kind='h723', files=[recovery_change])
        self.assertEqual(selection['suite'], 'recovery')
        tim_change = 'firmware/platforms/stm32/tim/src/timer.cpp'
        selection = hil.select_affected('origin/main', kind='h723', files=[tim_change])
        self.assertEqual(selection['suite'], 'nightly')
        for path in ('fixture/src/capture_hw.cpp', 'fixture/src/quad_hw.cpp', 'host/test/bench/fixture.py'):
            with self.subTest(path=path):
                self.assertEqual(hil.select_affected('origin/main', files=[path], kind='h723')['suite'],
                                 'nightly-recovery')
                self.assertEqual(hil.select_affected('origin/main', files=[path])['suite'], 'fixture')
        shared_checks = 'host/test/hil/_fixture_checks.py'
        self.assertEqual(hil.select_affected('origin/main', files=[shared_checks], kind='h723')['suite'], 'nightly')
        self.assertEqual(hil.select_affected('origin/main', files=[shared_checks])['suite'], 'fixture')
        self.assertEqual(hil.select_affected('origin/main', files=[tim_change, recovery_change],
                                             kind='h723')['suite'], 'nightly-recovery')
        self.assertEqual(hil.select_affected('origin/main', files=['fixture/src/capture_hw.cpp',
                                                                  'host/test/testgen_smoke.py'])['suite'],
                         'nightly')
        s3_change = 'firmware/targets/esp32s3/main/main.cpp'
        h723_change = 'firmware/targets/stm32h723/src/clocks.cpp'
        selection = hil.select_affected('origin/main', kind='h723', files=[s3_change, h723_change])
        self.assertEqual((selection['suite'], selection['only']), ('bare', None))
        self.assertEqual(selection['matched'], [h723_change])
        # The CDC smoke imports this helper; a change to it must still select the H723 suite.
        # The pin cases run motor_smoke.
        for helper in ('firmware/test/uart_comm/smoke_protocol_firmware.py', 'host/test/hil/pytest.ini',
                       'host/test/motor_smoke.py'):
            with self.subTest(helper=helper):
                selection = hil.select_affected('origin/main', kind='h723', files=[helper])
                self.assertEqual((selection['suite'], selection['matched']), ('bare', [helper]))

    def test_h723_safety_changes_select_the_images_that_inject_faults(self):
        def suite(*files):
            selection = hil.select_affected('origin/main', kind='h723', files=list(files))
            self.assertEqual((selection['only'], selection['matched']), (None, sorted(files)))
            return selection['suite']

        bench = ('firmware/components/core/src/safety.cpp', 'firmware/components/core_os/include/core_os/boot_info.hpp',
                 'firmware/components/diag/backend/freertos/src/diag_reporter.cpp',
                 'firmware/platforms/stm32/core_os/src/watchdog.cpp', 'firmware/platforms/stm32/iwdg/src/iwdg.cpp',
                 'firmware/targets/stm32h723/config/core_link_platform_config.hpp',
                 'firmware/test/uart_comm/smoke_core_firmware.py', 'firmware/test/uart_comm/smoke_safety_firmware.py',
                 'firmware/test/uart_comm/smoke_h723_cdc.py', 'firmware/test/uart_comm/protocol.py',
                 'firmware/platforms/stm32/cortex_m7/src/fault_handlers.cpp',
                 'firmware/platforms/stm32/cortex_m/src/fault_trampolines.cpp',
                 'firmware/targets/stm32h723/src/platform_hooks.cpp', 'host/test/bench/boards.py',
                 'host/test/hil/_helpers.py', 'host/test/hil/test_core.py', 'host/test/hil/test_h723.py',
                 'host/test/hil/stack_baseline_h723.json', 'tools/hil.py', 'tools/bench_fw.py')
        startup = ('firmware/targets/stm32h723/src/m7b_bench.cpp', 'firmware/targets/stm32h723/src/m7b_bench.hpp',
                   'firmware/targets/stm32h723/app/main.cpp', 'firmware/targets/stm32h723/CMakeLists.txt',
                   'firmware/platforms/stm32/core_os/src/kv_store_stm32.cpp',
                   'firmware/platforms/stm32/core_os/src/ota_stm32.cpp', 'host/test/bench/watchdog.py')
        for paths, expected in ((bench, 'bare-bench'), (startup, 'recovery')):
            for path in paths:
                with self.subTest(path=path):
                    self.assertTrue((hil.ROOT / path).is_file())
                    self.assertEqual(suite(path), expected)
        # The recovery suite holds the bench cases, so it wins; the fixture suite adds the recovery cases.
        self.assertEqual(suite(bench[0], startup[0]), 'recovery')
        self.assertEqual(suite(bench[0], 'firmware/platforms/stm32/tim/src/timer.cpp'), 'nightly')
        self.assertEqual(suite(startup[0], 'firmware/platforms/stm32/tim/src/timer.cpp'), 'nightly-recovery')

    def test_defers_wired_missing_and_insufficient_pool_pins(self):
        case = dict(nodeid='test.py::test_real', image='normal', needs=['bare'],
                    drives=['absent', 'linked'], pool=[9, 'ledc'])
        self.inventory.harness.roles['linked'] = 4
        reasons = hil.case_deferrals(case, self.inventory, {'main': 'COM99'}, self.args)
        self.assertEqual(reasons, ['missing-harness-role: absent',
                                   'gpio-not-declared-unconnected: linked',
                                   'needs 9 eligible unconnected GPIOs for pool check'])

    def test_empty_unsupported_suite_is_reported_without_board_io(self):
        with patch.object(hil, 'collect', return_value=[]), patch.object(boards, 'Device') as connect, \
                patch.object(hil, 'available_ports', return_value={'main': 'COM99'}):
            self.args.suite = 'aux-pair'
            report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': []}
            with BenchLock(self.args.lock_path) as lock:
                hil.Run(self.args, self.run, report).execute(lock)
        connect.assert_not_called()
        self.assertEqual(hil.overall(report), 'deferred')
        self.assertIn('aux-pair', report['run']['note'])

    def test_fixture_suite_collects_9_cases_and_defers_on_bare_only_inventory(self):
        cases = hil.collect(self.run, None)
        fixture_cases = [case for case in cases if hil.selected(case, 'fixture')]
        self.assertEqual(len(fixture_cases), 9)
        self.assertEqual(sum(1 for c in fixture_cases if c['image'] == 'normal'), 8)
        self.assertEqual(sum(1 for c in fixture_cases if c['image'] == 'bench'), 1)

        self.args.suite = 'fixture'
        self.args.only = 'encoder or stall_recovery'
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': []}
        with patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': None}), \
                patch.object(boards, 'Device') as connect, BenchLock(self.args.lock_path) as lock:
            hil.Run(self.args, self.run, report).execute(lock)
        connect.assert_not_called()
        self.assertEqual([row['id'] for row in report['tests']],
                         ['test_fixture.py::test_fixture_encoder', 'test_fixture.py::test_fixture_stall_recovery'])
        self.assertEqual(hil.overall(report), 'deferred')
        for row in report['tests']:
            self.assertEqual(row['reasons'], ['missing equipment: fixture'])
            self.assertEqual(row['attempts'], [])

    def test_h723_fixture_suite_fails_closed_without_fixture_roles(self):
        raw = (hil.ROOT / 'docs/bench.example.toml').read_text(encoding='utf-8')
        rec_only = (
            raw.replace('tags = ["bare"]', 'tags = ["bare", "fixture"]')
               .replace('# [boards.h723.fixture]\n# reset_target = 2\n# led = 26\n',
                        '[boards.h723.fixture]\nreset_target = 2\nled = 26\n')
        )
        inv_path = self.run / 'h723-rec-only.toml'
        inv_path.write_text(rec_only, encoding='utf-8')
        self.args.board = 'h723'
        self.args.inventory = inv_path
        self.args.suite = 'fixture'
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {'board_kind': 'h723'}, 'errors': []}
        with patch.object(hil, 'available_ports', return_value={'main': 'COM10', 'fixture': 'COM11'}), \
                patch.object(hil, 'device_for') as connect, BenchLock(self.args.lock_path) as lock:
            hil.Run(self.args, self.run, report).execute(lock)
        connect.assert_not_called()
        self.assertEqual(len(report['tests']), 9)
        self.assertTrue(all(row['verdict'] == 'deferred' and '--confirm-pins' in row['reasons'][0]
                            for row in report['tests']))

        self.args.confirm_pins = True
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {'board_kind': 'h723'}, 'errors': []}
        with patch.object(hil, 'available_ports', return_value={'main': 'COM10', 'fixture': 'COM11'}), \
                BenchLock(self.args.lock_path) as lock:
            with self.assertRaisesRegex(RuntimeError, 'missing .*fixture_roles'):
                hil.Run(self.args, self.run, report).execute(lock)

        # Recovery only checks reset_target + led_pin and proceeds without fixture_roles.
        self.args.suite = 'recovery'
        self.args.confirm_pins = False
        self.args.only = 'test_h723_fixture_qual'
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {'board_kind': 'h723'}, 'errors': []}
        with patch.object(hil, 'available_ports', return_value={'main': 'COM10', 'fixture': 'COM11'}), \
                patch.object(hil, 'cli_defaults', side_effect=RuntimeError('past-qualification')), \
                BenchLock(self.args.lock_path) as lock:
            with self.assertRaisesRegex(RuntimeError, 'past-qualification'):
                hil.Run(self.args, self.run, report).execute(lock)

    def test_nightly_keeps_bare_cases_and_defers_fixture_without_tag(self):
        self.args.suite = 'nightly'
        cases = hil.collect(self.run, 'motor_real_no_motor or servo_real_no_servo or test_fixture_')
        bare_cases = [c for c in cases if 'fixture' not in c['needs']]
        fixture_cases = [c for c in cases if 'fixture' in c['needs']]
        self.assertEqual(len(bare_cases), 2)
        self.assertEqual(len(fixture_cases), 9)
        self.inventory.harness.roles.update(enc_a=41, enc_b=42)
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': []}
        with patch.object(hil, 'collect', return_value=cases), \
                patch.object(hil, 'load_inventory', return_value=self.inventory), \
                patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': None}), \
                patch.object(hil, 'cli_defaults', side_effect=ValueError('leave board untouched')), \
                patch.object(boards, 'Device') as connect, BenchLock(self.args.lock_path) as lock:
            with self.assertRaisesRegex(ValueError, 'leave board untouched'):
                hil.Run(self.args, self.run, report).execute(lock)
        connect.assert_not_called()
        # Nightly runs every normal-image case on r8-xip, then again on generic.
        self.assertEqual([(row['id'], row['image']) for row in report['tests'] if row['verdict'] == 'pending'],
                         [(case['nodeid'], image) for case in bare_cases for image in ('normal', 'generic')])
        deferred = [row for row in report['tests'] if row['verdict'] == 'deferred']
        normal_fixture = [c['nodeid'] for c in fixture_cases if c['image'] == 'normal']
        self.assertTrue(normal_fixture)
        self.assertEqual(sorted(row['id'] for row in deferred if row['image'] == 'generic'), sorted(normal_fixture))
        self.assertEqual(len(deferred), 9 + len(normal_fixture))
        self.assertTrue(all(row['reasons'] == ['missing equipment: fixture'] for row in deferred))

    def test_qualified_fixture_fails_closed_when_roles_or_port_missing(self):
        raw = (hil.ROOT / 'docs/bench.example.toml').read_text(encoding='utf-8')
        raw = raw.replace('tags = ["bare", "aux-pair"]', 'tags = ["bare", "fixture"]')
        inv_path = self.run / 'qualified.toml'
        inv_path.write_text(raw, encoding='utf-8')
        self.args.suite = 'fixture'
        self.args.inventory = inv_path
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': []}
        with patch.object(hil, 'available_ports', return_value={'main': 'COM99', 'fixture': None}), \
                patch.object(boards, 'Device') as connect, BenchLock(self.args.lock_path) as lock:
            with self.assertRaisesRegex(RuntimeError, 'qualified fixture coverage failure'):
                hil.Run(self.args, self.run, report).execute(lock)
        connect.assert_not_called()

    def test_qualified_fixture_delegates_fixture_lock_after_bench_lock(self):
        raw = (hil.ROOT / 'docs/bench.example.toml').read_text(encoding='utf-8')
        raw = raw.replace('unconnected = [1, 2, 16, 39, 40, 41, 42, 47]',
                          'unconnected = [1, 2, 6, 7, 41, 42, 47]')
        raw = raw.replace('pwm = 39\ndir = 40\nservo = 16', 'pwm = 6\ndir = 7\nservo = 47')
        raw = raw.replace('tags = ["bare", "aux-pair"]', 'tags = ["bare", "fixture"]')
        raw += '\n[harness.fixture_roles]\npwm = 39\ndir = 40\nservo = 16\nenc_a = 17\nenc_b = 18\n'
        inv_path = self.run / 'qualified_ok.toml'
        inv_path.write_text(raw, encoding='utf-8')
        fix_lock = self.run / 'real-fixture.lock'
        self.args.suite = 'fixture'
        self.args.only = 'test_fixture_self_qualification'
        self.args.inventory = inv_path
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': [], 'stacks': {}, 'restore': {}}
        (self.run / 'cli.exe').touch()

        def fake_build(mode, logfile, image=None):
            return hil.bench_fw.AppImage(self.run / f'{mode}.bin', 'a' * 64, 'v', 'drivelink_v2')

        def fake_pytest(argv, logfile, **kwargs):
            if '--collect-only' in argv:
                col_path = Path(argv[argv.index('--hil-collect') + 1])
                write_json(col_path, [dict(
                    nodeid='test_fixture.py::test_fixture_self_qualification',
                    needs=['bare', 'fixture'],
                    image='normal',
                    drives=[],
                    checklist=['C2B-PICO'],
                    targets=['bench'],
                    pool=None,
                )])
                return 0
            self.assertEqual(kwargs['env'][hil.FIXTURE_LOCK_ENV], str(fix_lock.resolve()))
            self.assertTrue(kwargs['env'][hil.FIXTURE_OWNER_ENV])
            self.assertTrue(fix_lock.exists())
            dest = logfile.parent
            (dest / 'junit.xml').touch()
            node = 'test_fixture.py::test_fixture_self_qualification'
            phases = [{'phase': p, 'outcome': 'passed', 'duration_s': 0.1} for p in ('setup', 'call', 'teardown')]
            write_json(dest / 'session.json', {'results': {node: phases}, 'guard_errors': {}})
            write_json(dest / 'deferred.json', {'deferred': []})
            return 0

        with patch.dict(os.environ, {hil.FIXTURE_LOCK_ENV: str(fix_lock)}), \
                self.fake_bench('COM88', {'elf_sha256': 'a' * 64, 'running_slot': 0}, build=fake_build,
                                image=lambda path: fake_build('normal', None), pytest=fake_pytest) as fakes, \
                BenchLock(self.args.lock_path) as lock:
            hil.Run(self.args, self.run, report).execute(lock)
        self.assertEqual(report['boards']['fixture'], {'board_id': '4bda4c051b115dbb', 'port': 'COM88'})
        # The partition table comes from the normal build of the image the runner built.
        self.assertIn((hil.bench_fw.partition_table(hil.bench_fw.DEFAULT_IMAGE), 'partition-table.bin'), fakes.copies)
        self.assertFalse(fix_lock.exists())
        # The run and its recovery use a CLI copy that a later host build cannot replace.
        self.assertTrue((self.run / 'host-cli' / 'cli.exe').is_file())

    def run_for_ci(self):
        self.args.ci_result = self.run / 'ci-result.json'
        self.args.build_host = True
        result = hil.run(self.args)
        return result, json.loads(self.args.ci_result.read_text(encoding='utf-8'))

    def test_ci_busy_does_not_build_or_discover_ports(self):
        receipt = self.run / 'ci-result.json'
        # Exercise the private nightly workflow's public command line.
        argv = ['run', '--suite', 'nightly', '--build-host', '--lock-path', str(self.args.lock_path),
                '--inventory', str(self.inventory.path), '--ci-result', str(receipt)]
        with BenchLock(self.args.lock_path), patch.object(hil, 'invoke') as invoke, \
                patch.object(hil, 'available_ports') as ports:
            self.assertEqual(hil.main(argv), 0)
        self.assertEqual(json.loads(receipt.read_text(encoding='utf-8')), {'status': 'busy'})
        invoke.assert_not_called()
        ports.assert_not_called()
        self.assertEqual(list(self.run.glob('*/report.json')), [])

    def test_ci_corrupt_lock_and_pending_recovery_are_errors(self):
        for corrupt in (True, False):
            with self.subTest(corrupt=corrupt), patch.object(hil, 'invoke') as invoke, \
                    patch.object(hil, 'available_ports') as ports:
                if corrupt:
                    write_json(self.args.lock_path, {'token': 'private-owner-token'})
                else:
                    write_json(recovery_path(self.args.lock_path), {})
                code, result = self.run_for_ci()
                self.args.lock_path.unlink(missing_ok=True)
                self.assertEqual((code, result['status'], result['verdict']), (3, 'reported', 'error'))
                report = hil.read_report(Path(result['report_dir']))
                self.assertIn('malformed bench lock' if corrupt else 'unresolved bench recovery',
                              report['errors'][0])
                self.assertNotIn('private-owner-token', str(report))
                invoke.assert_not_called()
                ports.assert_not_called()

    def test_ci_build_holds_reclaimed_lock_and_reports_failure(self):
        write_json(self.args.lock_path, dict(pid=123, host=socket.gethostname(), command='old run',
                                            started='2026-12-08', token='stale-token', platform=sys.platform))

        def broken_build(argv, logfile, *, timeout):
            with self.assertRaises(BenchLockError):
                BenchLock(self.args.lock_path).acquire()
            self.assertEqual(argv[2:], ['--only', 'host-win', '--force'])
            logfile.write_text('build failed', encoding='utf-8')
            return 1

        with patch('bench.lock._pid_alive', side_effect=lambda pid: pid == os.getpid()), \
                patch.object(hil, 'invoke', side_effect=broken_build), patch.object(hil, 'available_ports') as ports:
            code, result = self.run_for_ci()
        self.assertEqual((code, result['status'], result['verdict']), (3, 'reported', 'error'))
        report = hil.read_report(Path(result['report_dir']))
        self.assertIn('host-validation.log', report['artifacts'])
        self.assertEqual(report['bench']['stale_takeover']['reason'], 'stale_pid')
        self.assertNotIn('token', report['bench']['lock'])
        self.assertNotIn('token', report['bench']['stale_takeover']['previous'])
        self.assertFalse(self.args.lock_path.exists())
        ports.assert_not_called()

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
            'schema': 1, 'verdict': 'pass-after-rerun', 'errors': [], 'boards': {}, 'stacks': {},
            'run': dict(id='demo', suite='bare', started='2026-12-08', ended='2026-12-08',
                        git={'sha': '1234567890', 'dirty': False}),
            'tests': [dict(verdict='pass-after-rerun', rerun=True, evidence=['test.log'])],
            'restore': dict(attempted=True, image='normal', image_verified=True, layout_verified=True,
                            disarmed=True, bench_refused=True),
            'artifacts': ['test.log'],
        }
        write_json(self.run / 'report.json', report)
        validated = hil.read_report(self.run)
        row = hil.draft_log(validated, self.run)
        self.assertIn('1 pass-after-rerun', row)
        self.assertIn('1 test needed a rerun', row)
        self.assertEqual(hil.summary(validated), '1 pass-after-rerun; 1 rerun')
        artifact.unlink()
        with self.assertRaisesRegex(ValueError, 'invalid evidence path'):
            hil.read_report(self.run)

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
        run = hil.Run(self.args, self.run, report)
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
        run = hil.Run(self.args, self.run, report)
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

    def restore_s3(self, board, normal, ota_sha, slot=0):
        flash, result = Mock(), {}
        with patch.object(hil, 'checked_board'), patch.object(hil, 'verify_snapshot'):
            hil.restore_board(board, flash, slot, normal, Snapshot(board.info['device_id'], [], [], []), result,
                              ota_sha=ota_sha)
        flash.write.assert_not_called()
        self.assertEqual(result, dict(slot=slot, image_verified=True, disarmed=True, layout_verified=True,
                                      bench_refused=True))

    def test_s3_restore_after_a_run_that_was_cut_off_in_its_ota_case(self):
        normal, candidate = self.s3_ota_images()
        states = {'home': (), 'open upload': (('ota-begin', 512, '00' * 32),),
                  'prepared upload': (('ota-upload', candidate.path, '--upload-only'),),
                  'b pending': (('ota-upload', candidate.path, '--no-confirm'),),
                  'b confirmed': (('ota-upload', candidate.path),),
                  'a pending': (('ota-upload', candidate.path), ('ota-upload', normal.path, '--no-confirm'))}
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
                    self.restore_s3(board, normal, candidate.elf_sha, slot)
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
                self.restore_s3(board, normal, candidate.elf_sha)
            self.assertEqual(board.status(), left)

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
        args = Namespace(run=str(self.run), lock_path=self.args.lock_path, board=None, inventory=self.inventory.path)
        with patch('bench.inventory.PortSpec.resolve', return_value='COM99'), \
                patch.object(hil, 'device_for', return_value=board), patch.object(hil, 'checked_board'), \
                patch.object(hil, 'verify_snapshot'), redirect_stdout(io.StringIO()):
            write_json(guard, record)  # a record from before the second image was named
            with self.assertRaisesRegex(RuntimeError, 'OTA state or active slot changed'):
                hil.recover(args)
            self.assertTrue(guard.is_file())
            write_json(guard, dict(record, ota_sha=candidate.elf_sha))
            self.assertEqual(hil.recover(args), 0)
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
            run = hil.Run(self.args, self.run, {'errors': []})
            run.inventory, run.device, run.lock = Mock(), Mock(), Mock()
            built.clear()
            with self.subTest(verdict=verdict), patch.object(bench_fw, 'build_app', side_effect=build), \
                    patch.object(bench_fw, 'partition_table', return_value=table), redirect_stdout(io.StringIO()):
                run.prepare_flash('COM99', [core, *([dict(ota, verdict=verdict)] if verdict else [])])
                self.assertEqual(built, modes)
                self.assertEqual(run.ota_image is not None, verdict == 'pending')
        candidate_version = 'normal'  # the pair must differ in the version too
        with patch.object(bench_fw, 'build_app', side_effect=build), redirect_stdout(io.StringIO()), \
                patch.object(bench_fw, 'partition_table', return_value=table), \
                self.assertRaisesRegex(ValueError, 'distinct production candidate'):
            hil.Run(self.args, self.run, {'errors': []}).prepare_flash('COM99', [dict(ota, verdict='pending')])

    def h723_recovery_run(self):
        """A retained H723 run folder and its recovery record, as Run.execute leaves them."""
        uid = '0123456789abcdef01234567'
        inventory = self.run / 'inventory.toml'
        inventory.write_text((hil.ROOT / 'docs/bench.example.toml').read_text(encoding='utf-8'), encoding='utf-8')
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
        args = Namespace(run=str(directory), lock_path=lock, board='h723', inventory=inventory)
        return args, directory, cli, recovery_path(lock, 'h723')

    def test_h723_recover_uses_pinned_artifacts_and_clears_only_after_verified_restore(self):
        args, directory, cli, guard = self.h723_recovery_run()
        # The nightly rebuilt the checkout the run's CLI came from.
        cli.write_bytes(b'cli from a later commit')
        with patch.object(hil, 'restore_board') as restore, self.assertRaisesRegex(ValueError, 'recovery CLI'):
            hil.recover(args)
        restore.assert_not_called()
        self.assertTrue(guard.is_file())
        cli.write_bytes(b'cli at the tested commit')

        # An S3 harness edit leaves the H723 inventory digest, and so its recovery, valid.
        inventory = Path(args.inventory)
        inventory.write_text(inventory.read_text(encoding='utf-8').replace('servo = 16\n', ''), encoding='utf-8')
        seen = []

        def restore_board(device, flash, slot, normal, snapshot, result, *, recovery_root, kind, ota_sha):
            self.assertIsNone(ota_sha)  # the record names no second image
            seen.append((device.cli_path, type(flash.flash), flash.flash.allow_existing_dfu, kind, slot,
                         normal.elf_sha, recovery_root))
            if len(seen) == 1:
                raise RuntimeError('saved layout differs')
            result.update(image_verified=True, layout_verified=True, disarmed=True)

        with patch.object(hil, 'restore_board', side_effect=restore_board):
            with self.assertRaisesRegex(RuntimeError, 'saved layout differs'):
                hil.recover(args)
            self.assertTrue(guard.is_file())
            self.assertFalse((directory / 'recovery-result.json').exists())
            with redirect_stdout(io.StringIO()):
                self.assertEqual(hil.recover(args), 0)
        self.assertEqual(seen[-1], (cli, h723_ota.H723OtaFlash, True, 'h723', 0, 'cd' * 32, directory))
        self.assertFalse(guard.exists())
        self.assertTrue(hil.read_json(directory / 'recovery-result.json')['layout_verified'])

    def test_h723_recover_refuses_changed_artifacts_and_keeps_the_record(self):
        args, directory, _, guard = self.h723_recovery_run()
        for name in ('normal.bin', 'memory_map.json'):
            path = directory / name
            saved = path.read_bytes()
            path.write_bytes(saved + b' ')
            with self.subTest(name=name), patch.object(hil, 'restore_board') as restore:
                with self.assertRaisesRegex(ValueError, 'app or memory map'):
                    hil.recover(args)
                restore.assert_not_called()
                self.assertTrue(guard.is_file())
            path.write_bytes(saved)

    def test_h723_recover_gives_the_writer_the_recorded_digest(self):
        # The writer's own check must hold also if the check of the artifacts did not.
        args, directory, _, guard = self.h723_recovery_run()
        recorded = hil.read_json(guard)['normal_bin_sha']
        with (directory / 'normal.bin').open('ab') as image:
            image.write(b' ')
        with patch.object(boards.WeActH723, 'check_artifacts'), patch.object(hil, 'restore_board') as restore, \
                redirect_stdout(io.StringIO()):
            hil.recover(args)
        writer = restore.call_args.args[1].flash
        self.assertEqual((writer.digests, writer.dfu.digests), ({'normal.bin': recorded},) * 2)

    def test_h723_recover_resets_a_held_board_only_after_a_change(self):
        args, _, _, guard = self.h723_recovery_run()
        record = hil.read_json(guard)
        for mutated in (True, False):
            write_json(guard, dict(record, mutated=mutated))
            with self.subTest(mutated=mutated), patch.object(hil, 'restore_board') as restore, \
                    patch.object(boards, 'h723_reach_dfu', return_value=False) as reach_dfu, \
                    redirect_stdout(io.StringIO()):
                hil.recover(args)
                self.assertEqual(reach_dfu.called, mutated)
                self.assertIs(restore.call_args.args[1].flash.allow_existing_dfu, mutated)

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

    def test_batch_rerun_keeps_both_junit_files_and_verdicts(self):
        node = 'test_example.py::test_case'
        run = hil.Run(self.args, self.run, {'stacks': {}})
        run.lock = Mock(path=self.args.lock_path, info=Mock(token='owner'))
        run.inventory, run.cli, run.stack_file = self.inventory, self.run / 'cli', self.args.stack_baseline
        run.slot, run.images = 0, {'normal': Mock(elf_sha='a' * 64)}
        run.probes = {}
        run.flash = Mock()
        row = dict(id=node, attempts=[], reasons=[], duration_s=0, evidence=[])

        def fake_pytest(argv, logfile, **kwargs):
            destination = logfile.parent
            final = 'rerun' in destination.name
            phases = [
                {'phase': phase, 'outcome': 'passed' if final or phase != 'call' else 'failed',
                 'duration_s': 1} for phase in ('setup', 'call', 'teardown')
            ]
            (destination / 'junit.xml').touch()
            write_json(destination / 'session.json', {'results': {node: phases}, 'guard_errors': {}})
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
        self.assertEqual(len(list(self.run.glob('*/junit.xml'))), 2)

    def write_history(self, name, *rows, kind='h723'):
        (self.run / name).mkdir()
        tests = [dict(id=case, verdict=verdict, rerun=rerun, attempts=[{}] * attempts)
                 for case, verdict, rerun, attempts in rows]
        report = {'run': {'board_kind': kind} if kind else {}, 'tests': tests}
        write_json(self.run / name / 'report.json', report)
        return report

    def test_reruns_are_counted_for_each_case_over_the_kept_runs(self):
        self.write_history('a', ('stack', 'pass-after-rerun', True, 2), ('time', 'pass', False, 1))
        self.write_history('b', ('stack', 'fail', True, 2), ('time', 'deferred', False, 0))
        self.write_history('c', ('stack', 'pass', False, 1), ('cdc', 'error', False, 1))
        self.write_history('other-board', ('stack', 'fail', True, 2), kind=None)  # an old S3 report names no kind
        for name, text in (('no-tests', '{"run": {"board_kind": "h723"}}'), ('cut-short', '{"run"'), ('list', '[]')):
            (self.run / name).mkdir()
            (self.run / name / 'report.json').write_text(text, encoding='utf-8')
        history = hil.case_history(self.run, 'h723')
        self.assertEqual(history, {'stack': dict(runs=3, failed=1, reruns=2), 'time': dict(runs=1, failed=0, reruns=0),
                                   'cdc': dict(runs=1, failed=1, reruns=0)})
        self.assertEqual(hil.case_history(self.run, 'esp32s3'), {'stack': dict(runs=1, failed=1, reruns=1)})

        report = self.write_history('d', ('stack', 'pass-after-rerun', True, 2), ('time', 'pass', False, 1))
        hil.add_history(report, self.run, 'h723')
        self.assertEqual(report['tests'][0]['history'], dict(runs=4, failed=1, reruns=3))
        self.assertNotIn('history', report['tests'][1])

        for more, cases in ((False, ['stack', 'cdc']), (True, ['stack', 'cdc', 'time'])):
            with patch.object(hil, 'selected_kind', return_value='h723'), \
                    redirect_stdout(io.StringIO()) as printed:
                self.assertEqual(hil.reruns_cmd(Namespace(lock_path=self.args.lock_path, all=more)), 0)
            lines = printed.getvalue().splitlines()
            self.assertEqual([line.split(':')[0] for line in lines[:-1]], cases)
            self.assertEqual(lines[0], 'stack: 4 runs, 1 failed, 3 reruns')
            self.assertEqual(lines[-1], '2 of 3 h723 cases failed or needed a rerun in the kept runs')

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

    def test_a_rerun_after_recovery_cases_starts_in_a_new_boot(self):
        stack, recovery = 'test_h723.py::test_h723_stack', RECOVERY_CASE + 'test_h723_unconfirmed_rollback'
        for ids, steps in (((stack, recovery), ['reboot', 'verify', stack, 'verify', recovery]),
                           ((stack,), ['verify', stack])):
            done = []
            run = hil.Run(self.args, self.run, {})
            run.kind = 'h723'
            run.reboot = lambda reason, done=done: done.append('reboot')
            run.verify = lambda mode, done=done: done.append('verify')
            run.run_group = lambda mode, rows, name, done=done: done.extend(row['id'] for row in rows)
            passed = dict(id='test_h723.py::test_h723_cdc', verdict='pass')
            run.rerun_failed('normal', [*(dict(id=case, verdict='fail') for case in ids), passed])
            self.assertEqual(done, steps)

    def restore_run(self, mutated):
        report = {'errors': [], 'restore': {}, 'tests': []}
        run = hil.Run(self.args, self.run, report)
        run.guard, run.recovery = self.guarded(mutated)
        run.images['normal'] = Mock()
        run.slot, run.snapshot, run.device = 0, Mock(), Mock()
        return run, report

    def test_h723_restore_does_not_reset_for_deferred_recovery(self):
        self.args.suite = 'nightly-recovery'
        for recovery_verdict in ('deferred', 'pass'):
            with self.subTest(recovery_verdict=recovery_verdict):
                run, report = self.restore_run(mutated=True)
                run.kind, run.flash, run.fixture_lock, run.inventory = 'h723', Mock(), Mock(), Mock()
                report['tests'] = [
                    {'id': 'test_h723_fixture.py::test_h723_fixture_pwm', 'verdict': 'pass'},
                    {'id': RECOVERY_CASE + 'test_h723_fixture_qual', 'verdict': recovery_verdict},
                ]
                with patch.object(hil, 'restore_board'), patch.object(boards, 'h723_reach_dfu') as reach_dfu:
                    run.restore()
                self.assertEqual(reach_dfu.called, recovery_verdict == 'pass')
                self.assertFalse(run.guard.exists())

    def test_h723_restore_resets_only_a_changed_board_of_a_recovery_run_with_the_fixture(self):
        for suite, mutated, fixture_lock, reset in (
                ('recovery', True, Mock(), True), ('nightly-recovery', True, Mock(), True),
                ('recovery', True, None, False), ('nightly', True, Mock(), False),
                ('recovery', False, Mock(), False)):
            with self.subTest(suite=suite, mutated=mutated, fixture_lock=bool(fixture_lock)):
                self.args.suite = suite
                run, report = self.restore_run(mutated)
                writer = Mock(allow_existing_dfu=None)
                run.kind, run.fixture_lock, run.inventory = 'h723', fixture_lock, Mock()
                run.flash = hil.GuardedFlash(writer, run.guard, run.recovery)
                report['tests'] = [{'id': RECOVERY_CASE + 'test_h723_fixture_qual', 'verdict': 'pass'}]
                with patch.object(hil, 'restore_board'), \
                        patch.object(boards, 'h723_reach_dfu', return_value=False) as reach_dfu:
                    run.restore()
                self.assertEqual(reach_dfu.called, reset)
                # The writer inside the guard takes a board that is already in ROM DFU only after a change.
                self.assertIs(writer.allow_existing_dfu, mutated)

    def test_h723_recovery_images_are_built_only_for_a_pending_recovery_case(self):
        image = self.run / 'built.bin'
        image.write_bytes(h723_image.description(bytes.fromhex('cd' * 32)) + b'app')
        for verdict, modes in (('pending', ['off', *boards.WeActH723.recovery_images]), ('deferred', ['off'])):
            run = hil.Run(self.args, self.run, {'errors': []})
            run.kind, run.inventory, run.device, run.lock = 'h723', Mock(), Mock(), Mock()
            rows = [dict(id='test_h723.py::test_h723_cdc', image='normal', verdict='pending'),
                    dict(id=RECOVERY_CASE + 'test_h723_fixture_qual', image='normal', verdict=verdict)]
            with self.subTest(verdict=verdict), patch.object(bench_fw, 'find_stm32_programmer'), \
                    patch.object(bench_fw, 'build_h723_app', return_value=Mock(path=image)) as build, redirect_stdout(io.StringIO()):
                flash, artifacts = run.prepare_flash(None, rows)
                self.assertEqual([call.args[1] for call in build.call_args_list], modes)
                self.assertEqual(flash.digests, {'normal.bin': artifacts['normal_bin_sha']})

    def h723_bench_run(self, build):
        """A bare-bench run of an H723 that built both its images with `build`, on a board that runs `normal` in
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
        run = hil.Run(self.args, self.run, {'errors': [], 'boards': {'main': {'images': []}}})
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
            self.assertEqual(set(artifacts), {'memory_map_sha', 'normal_bin_sha'})  # all that a restore writes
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
                                                  'run': dict(id='demo', suite='bare', started='2026-12-08',
                                                              git={'sha': '1234567'})}, self.run))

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
        path = self.run / 'bench.toml'
        path.write_text(text, encoding='utf-8')
        answers = {'status': {'arm_state': 0, 'flags': 8}, 'ota-status': {'running_slot': 1, 'pending_confirm': True},
                   'instances': [{'type': 5, 'instance': 0, 'label': 'control'}, {'type': 33, 'instance': 0, 'label': 'left'}]}
        board = Mock(side_effect=lambda op: answers[op])
        board.connect.return_value = dict(
            device_id='02444c010203', firmware_version='0.3.2', image='esp32s3-r8-xip', build_id='ab12', protocol_version=15,
            flags=5, loops=[{'name': 'control', 'rate_hz': 1000}])
        ports = {'main': 'COM3', 'f411': 'COM13', 'aux-console': 'COM5'}
        out = io.StringIO()
        with patch.object(hil, 'connected_port', side_effect=lambda resolve: ports.get(resolve.__self__.role)), \
                patch.object(hil, 'device_for', return_value=board), patch.object(hil, 'cli_defaults', return_value=('cli', {})), \
                patch.object(hil, 'board_lock_path', side_effect=lambda kind: self.run / f'{kind}.lock'), \
                patch.object(hil, 'resource_lock_path', side_effect=lambda name: self.run / f'{name}.lock'), \
                patch.object(hil, 'require_recovered'), \
                patch.object(hil, 'capture', return_value='x\naux boot board=blackpill transport=i2c\n'), redirect_stdout(out):
            self.assertEqual(hil.main(['status', '--all', '--inventory', str(path)]), 0)
        self.assertEqual({call.args[0] for call in board.call_args_list}, {'status', 'ota-status', 'instances'})  # reads only
        for line in ('main (esp32s3): COM3', 'esp32s3-r8-xip 0.3.2, build ab12, protocol v15, slot 1',
                     'disarmed, pending reboot, unsaved settings, update waits for confirmation',
                     'loops: control 1000 Hz; modules: 33:0 left', 'h723: absent', 'f411: COM13',
                     'board=blackpill transport=i2c', 'aux (s3-aux): COM5', 'note: left on the 100 kHz image', 'fixture: absent'):
            self.assertIn(line, out.getvalue())

    def status_all(self, text, connected_port, cli_error=None):
        path = self.run / 'bench.toml'
        path.write_text(text, encoding='utf-8')
        out = io.StringIO()
        with patch.object(hil, 'connected_port', side_effect=connected_port), \
                patch.object(hil, 'board_lock_path', side_effect=lambda kind: self.run / f'{kind}.lock'), \
                patch.object(hil, 'resource_lock_path', side_effect=lambda name: self.run / f'{name}.lock'), \
                patch.object(hil, 'cli_defaults', side_effect=cli_error or ValueError('host CLI missing')), \
                patch.object(hil, 'capture', return_value=''), redirect_stdout(out):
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
        self.assertIn('not read: hil: no Qt', self.status_all(example, connected, SystemExit('hil: no Qt')))
        with BenchLock(self.run / 'aux-peer.lock'):  # aux_hil_bench.py is reading the F411's console
            self.assertIn('busy: ', self.status_all(example, connected))
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            hil.main(['status', '--all', '--board', 'h723'])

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

    def test_affected_component_mappings_escalation_and_fallback(self):
        servo = hil.select_affected('origin/main', files=['firmware/components/mod_servo/src/servo_pwm.cpp'])
        self.assertEqual(servo['suite'], 'bare')
        self.assertEqual(servo['only'], 'test_servo or test_hardware_smoke or test_conformance')

        motor = hil.select_affected('origin/main', files=['firmware/components/mod_motor/src/pwm_dir.cpp'])
        self.assertEqual(motor['suite'], 'bare-bench')
        self.assertEqual(motor['only'], 'test_motor or test_hardware_smoke or test_conformance')

        for path in ('firmware/components/mod_imu_i2c/src/module.cpp',
                     'firmware/components/imu_fusion/src/orientation_filter.cpp', 'vendor/xio_fusion/Fusion/FusionAhrs.c'):
            with self.subTest(path=path):
                imu = hil.select_affected('origin/main', files=[path])
                self.assertEqual(imu['suite'], 'bare')
                self.assertEqual(imu['only'], 'test_imu or test_hardware_smoke or test_conformance')

        aux = hil.select_affected('origin/main', files=['firmware/components/mod_aux_link/src/engine.cpp'])
        self.assertEqual(aux['suite'], 'bare')
        self.assertEqual(aux['only'], 'test_aux or test_hardware_smoke or test_conformance')
        self.assertEqual(aux['notes'], ['aux cases need the aux-pair suite (Phase E); deferred on a bare bench'])

        for path in ('firmware/platforms/esp_idf/bus_master_idf/src/i2c.cpp',
                     'firmware/components/mod_bus/include/mod_bus/i2c_ports.hpp'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertEqual((selected['suite'], selected['only']),
                                 ('bare', 'test_aux or test_imu or test_hardware_smoke or test_conformance'))

        for path in ('firmware/platforms/esp_idf/motor_hal/src/esp_motor.cpp',
                     'firmware/platforms/esp_idf/module_adapters_idf/src/motor_hw_idf.cpp'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertEqual((selected['suite'], selected['only']), (motor['suite'], motor['only']))

        # Link and its device dependencies also need the UART app. Test-only changes narrow.
        uart = hil.select_affected('origin/main', files=['firmware/test/uart_comm/pytest_uart_comm.py'])
        self.assertEqual(uart['suite'], 'nightly')
        self.assertIsNone(uart['only'])
        uart_test = hil.select_affected('origin/main', files=['host/test/hil/test_uart_comm.py'])
        self.assertEqual((uart_test['suite'], uart_test['only']), ('nightly', 'test_uart_comm'))
        for path in ('firmware/components/link/src/link.cpp',
                     'firmware/platforms/esp_idf/uart_comm/src/uart_transport.cpp',
                     'firmware/components/rtos_util/include/rtos_sync.hpp',
                     'firmware/components/rtos_util/backend/freertos/src/rtos_sync.cpp',
                     'firmware/platforms/esp_idf/rtos_util/src/task_platform.cpp',
                     'firmware/components/os_base/include/core_os/clock.hpp',
                     'firmware/components/os_base/backend/freertos/src/sync.cpp',
                     'firmware/platforms/esp_idf/os_base/src/clock.cpp'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertEqual((selected['suite'], selected['only']), ('nightly', None))

        mock = hil.select_affected('origin/main', files=['firmware/components/mod_mock/src/modules.cpp'])
        self.assertEqual(mock['suite'], 'bare')
        self.assertIn('test_conformance', mock['only'])

        # Escalates suite and merges unique -k terms.
        merged = hil.select_affected(
            'origin/main',
            files=[
                'firmware/components/mod_servo/src/servo_pwm.cpp',
                'firmware/components/mod_motor/src/pwm_dir.cpp',
            ],
        )
        self.assertEqual(merged['suite'], 'bare-bench')
        self.assertEqual(merged['only'], 'test_motor or test_hardware_smoke or test_conformance or test_servo')

        # Core clears narrow -k filter and runs full bare-bench suite.
        core = hil.select_affected(
            'origin/main',
            files=[
                'firmware/components/mod_servo/src/servo_pwm.cpp',
                'firmware/components/core/src/core.cpp',
            ],
        )
        self.assertEqual(core['suite'], 'bare-bench')
        self.assertIsNone(core['only'])

        # Uncovered firmware path falls back to full bare.
        fw_other = hil.select_affected('origin/main', files=['firmware/components/new_widget/src/widget.cpp'])
        self.assertEqual(fw_other['suite'], 'bare')
        self.assertIsNone(fw_other['only'])

        # The wire library, harness and runner run under every case: full bare-bench.
        for path in ('protocol/defs/actuator.servo_pwm.yaml', 'host/test/hil/_conformance.py',
                     'host/test/bench/layout.py', 'tools/hil.py', 'tools/bench_fw.py', 'tools/s3_images.py',
                     'host/test/aux_bus_bench.py',
                     'firmware/targets/esp32s3/main/main.cpp', 'firmware/targets/esp32s3/CMakeLists.txt',
                     'firmware/targets/esp32s3/partitions.csv', 'firmware/targets/esp32s3/sdkconfig.defaults'):
            selection = hil.select_affected('origin/main', files=[path])
            self.assertEqual((selection['suite'], selection['only']), ('bare-bench', None), path)

        # Smoke scripts map to the tests that import them.
        servo_smoke = hil.select_affected('origin/main', files=['host/test/servo_smoke.py'])
        self.assertEqual((servo_smoke['suite'], servo_smoke['only']), ('bare', 'test_servo'))
        motor_smoke = hil.select_affected('origin/main', files=['host/test/motor_smoke.py'])
        self.assertEqual(motor_smoke['suite'], 'bare-bench')
        self.assertEqual(motor_smoke['only'], 'test_motor or test_aux or test_capture or test_servo or test_testgen')
        other = hil.select_affected('origin/main', files=['host/test/new_helper.py'])
        self.assertEqual((other['suite'], other['only']), ('bare', None))

    def test_affected_ignores_non_hil_paths_and_skips_board_io(self):
        none = hil.select_affected('origin/main', files=[
            'docs/bench.md', 'plans/hil_automation/roadmap.md', 'host/gui/Main.qml', 'firmware/README.md',
            'firmware/components/core/README.md', 'firmware/test/native/test_core.cpp',
            'host/test/hil/tests/test_conformance_unit.py', 'host/test/bench/tests/test_lock.py',
            'host/test/test_aux_bus_bench.py'])
        self.assertIsNone(none['suite'])
        self.assertIsNone(none['only'])
        self.assertEqual(none['matched'], [])

        with patch.object(hil, 'select_affected', return_value=none), \
                patch.object(hil, 'load_inventory') as inv, \
                patch.object(hil, 'collect') as collect, \
                patch.object(boards, 'Device') as device, \
                patch.object(hil, 'runs_root', return_value=self.run):
            code = hil.run(Namespace(
                affected='origin/main', worktree=False, lock_path=self.args.lock_path,
                inventory=self.inventory.path, cli=None, suite=None, only=None,
                probe_async=None, probe_link=None, stack_baseline=self.args.stack_baseline,
            ))
        self.assertEqual(code, 0)
        inv.assert_not_called()
        collect.assert_not_called()
        device.assert_not_called()
        self.assertEqual(list(self.run.glob('*/report.json')), [])  # no run folder, nothing to log

    def test_affected_git_error_exits_3_and_worktree_unions_paths(self):
        error = subprocess.CalledProcessError(128, ['git'], stderr=b'bad rev')
        with patch.object(hil.state, 'git', side_effect=error):
            with self.assertRaisesRegex(RuntimeError, 'git diff failed: bad rev; pass --suite instead'):
                hil.select_affected('bad-ref')
            stderr = io.StringIO()
            with redirect_stderr(stderr), patch.object(hil, 'runs_root', return_value=self.run):
                self.assertEqual(hil.main(['run', '--affected', 'bad-ref',
                                           '--lock-path', str(self.args.lock_path)]), hil.EXIT['error'])
                self.assertEqual(hil.main(['affected', 'bad-ref']), hil.EXIT['error'])
        self.assertIn('git diff failed', stderr.getvalue())
        self.assertEqual(list(self.run.glob('*/report.json')), [])

        renamed = []
        with patch.object(hil.state, 'git', side_effect=lambda *args: renamed.append(args) or b''):
            hil.changed_files('origin/main', worktree=True)
        self.assertTrue(all('--no-renames' in args for args in renamed if args[0] == 'diff'))

        responses = [
            b'docs/notes.md\x00',
            b'firmware/components/mod_servo/a.cpp\x00',
            b'firmware/components/mod_imu_i2c/b.cpp\x00',
            b'host/test/hil/test_conformance.py\x00',
        ]
        with patch.object(hil.state, 'git', side_effect=responses) as git_mock:
            paths = hil.changed_files('origin/main', worktree=True)
        self.assertEqual(git_mock.call_count, 4)
        self.assertEqual(paths, [
            'docs/notes.md',
            'firmware/components/mod_imu_i2c/b.cpp',
            'firmware/components/mod_servo/a.cpp',
            'host/test/hil/test_conformance.py',
        ])

    def test_affected_cli_flags_and_subcommand(self):
        with redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                hil.main(['run', '--affected', 'origin/main', '--suite', 'bare'])
            with self.assertRaises(SystemExit):
                hil.main(['run', '--affected', 'origin/main', '--only', 'test_core'])
            with self.assertRaises(SystemExit):
                hil.main(['run', '--worktree'])

        stdout = io.StringIO()
        sample = {
            'base': 'origin/main', 'worktree': True, 'suite': 'bare', 'only': 'test_servo or test_conformance',
            'files': ['firmware/components/mod_servo/x.cpp'],
            'matched': ['firmware/components/mod_servo/x.cpp'],
            'reason': '1 affected file(s)',
        }
        with patch.object(hil, 'select_affected', return_value=sample), redirect_stdout(stdout):
            code = hil.main(['affected', 'origin/main', '--worktree', '--json'])
        self.assertEqual(code, 0)
        parsed = json.loads(stdout.getvalue())
        self.assertEqual(parsed['suite'], 'bare')
        self.assertEqual(parsed['only'], 'test_servo or test_conformance')


    # V7: the generic S3 image (design §10 of the finished esp32s3_images plan).
    def test_affected_paths_that_differ_between_images_also_run_bare_on_generic(self):
        for path in ('firmware/targets/esp32s3/sdkconfig.defaults', 'firmware/targets/esp32s3/sdkconfig.r8-xip',
                     'firmware/targets/esp32s3/sdkconfig.r2-xip', 'firmware/targets/esp32s3/partitions.csv',
                     'firmware/targets/esp32s3/main/app_descriptor.cpp',
                     'firmware/targets/esp32s3/main/Kconfig.projbuild',
                     'firmware/platforms/esp_idf/core_os/src/core_os_idf.cpp',
                     'firmware/platforms/esp_idf/core_os/src/device_identity.cpp',
                     'firmware/components/core_os/include/core_os/memory.hpp',
                     'firmware/components/core_os/include/core_os/capture_memory.hpp',
                     'firmware/components/core/src/boot.cpp', 'firmware/components/core/src/core.cpp',
                     'firmware/components/core/include/core/core_config.hpp',
                     'firmware/components/core/src/link_settings.cpp',
                     'firmware/components/core/src/layout_validation.cpp',
                     'firmware/components/core/src/pending_layout.cpp',
                     'firmware/components/core/src/command_service.cpp',
                     'firmware/components/core/src/command_system.cpp',
                     'firmware/components/core/src/command_layout.cpp',
                     'firmware/components/core/src/command_groups.cpp',
                     'firmware/components/core/src/command_describe.cpp',
                     'firmware/components/core/priv_include/command_helpers.hpp',
                     'tools/bench_fw.py', 'tools/s3_images.py'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertEqual((selected['suite'], selected['only'], selected['generic']),
                                 ('bare-bench', None, True))
                self.assertIn('bare cases on generic', selected['reason'])
        # The S3 board's pin groups in hwcaps select the bare suite, on both images.
        for path in ('hwcaps/defs/boards/esp32s3_devkit.yaml', 'hwcaps/boards/board_esp32s3_devkit.cpp',
                     'hwcaps/defs/mcus/esp32s3.yaml', 'hwcaps/mcus/mcu_esp32s3.cpp',
                     'hwcaps/include/drivelink/hwcaps/pin_set.hpp', 'hwcaps/src/mcu.cpp', 'hwcaps/src/checker.cpp',
                     'hwcaps/include/drivelink/hwcaps/drive.hpp', 'hwcaps/src/drive.cpp', 'hwcaps/src/find_first.hpp',
                     'tools/hwcaps/model.py', 'tools/hwcaps/emit_cpp.py'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertEqual((selected['suite'], selected['only'], selected['generic']), ('bare', None, True))
        # Changes that are the same on every image stay on r8-xip.
        for path in ('firmware/components/core/src/loop.cpp', 'firmware/components/mod_servo/src/servo_pwm.cpp',
                     'firmware/components/mod_motor/src/pwm_dir.cpp', 'tools/hil.py',
                     'firmware/targets/esp32s3/sdkconfig.bench', 'firmware/targets/esp32s3/sdkconfig.debug',
                     'firmware/test/uart_comm/pytest_uart_comm.py', 'host/test/servo_smoke.py'):
            with self.subTest(path=path):
                selected = hil.select_affected('origin/main', files=[path])
                self.assertIsNotNone(selected['suite'])
                self.assertFalse(selected['generic'])
        self.assertFalse(hil.select_affected('origin/main', files=['docs/bench.md'])['generic'])
        # I2C pin groups are checked by the core layout validator. Both
        # clients exercise the same transport on each S3 image.
        i2c = hil.select_affected('origin/main', files=['firmware/components/mod_bus/src/bus_i2c.cpp'])
        self.assertEqual((i2c['suite'], i2c['generic']), ('bare', False))
        self.assertIn('test_imu', i2c['only'])
        self.assertIn('test_aux', i2c['only'])
        # Every image-specific path also selects a suite, and none is ignored.
        for pattern in hil.AFFECTED_GENERIC:
            with self.subTest(pattern=pattern):
                self.assertIsNotNone(hil.select_affected('origin/main', files=[pattern])['suite'])
        mixed = hil.select_affected('origin/main', files=['firmware/components/mod_servo/src/servo_pwm.cpp',
                                                         'firmware/targets/esp32s3/partitions.csv'])
        self.assertEqual((mixed['suite'], mixed['only'], mixed['generic']), ('bare-bench', None, True))
        # The H723 has no generic image.
        h723 = hil.select_affected('origin/main', files=['tools/bench_fw.py'], kind='h723')
        self.assertEqual((h723['suite'], h723['generic']), ('bare-bench', False))

    def test_run_images_add_generic_for_normal_cases_in_nightly_and_generic_bare_runs(self):
        def case(image='normal', needs=('bare',), boards=('esp32s3',)):
            return dict(nodeid='test_x.py::test_x', image=image, needs=needs, targets=('bench',), boards=boards)

        normal, bench, app = case(), case('bench'), case('hil-app')
        fixture, stall = case(needs=('bare', 'fixture')), case(needs=('bare', 'bench-stall'))
        expect = {
            ('nightly', False): [('normal', 'generic'), ('bench',), ('hil-app',), ('normal', 'generic'),
                                 ('normal', 'generic')],
            ('bare', False): [('normal',), (), (), (), ()],
            ('bare', True): [('normal', 'generic'), (), (), (), ()],
            ('bare-bench', True): [('normal', 'generic'), ('bench',), (), (), ()],
            ('fixture', True): [(), (), (), ('normal',), ()],
            ('aux-pair', True): [(), (), (), (), ()],
        }
        for (suite, generic), images in expect.items():
            with self.subTest(suite=suite, generic=generic):
                self.assertEqual([hil.run_images(c, suite, generic=generic)
                                  for c in (normal, bench, app, fixture, stall)], images)
        h723 = case(boards=('h723',))
        self.assertEqual(hil.run_images(h723, 'nightly', 'h723'), ('normal',))
        self.assertEqual(hil.run_images(h723, 'bare', 'h723', generic=True), ('normal',))

    def test_generic_defers_ota_and_rejects_the_h723(self):
        ota = dict(nodeid='test_ota.py::test_ota_round_trip', image='normal', needs=('bare',), drives=(), pool=None,
                   checklist=())
        ports = {'main': 'COM99'}
        self.assertEqual(hil.case_deferrals(ota, self.inventory, ports, self.args), [])
        self.assertEqual(hil.case_deferrals(ota, self.inventory, ports, self.args, 'generic'),
                         ['OTA runs from the r8-xip normal image only'])
        row = hil.test_row(ota, [], 'generic')
        self.assertEqual((row['image'], row['id']), ('generic', ota['nodeid']))
        self.args.generic = True
        self.args.board = 'h723'
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {'board_kind': 'h723'}, 'errors': []}
        with patch.object(boards, 'Device') as device, patch.object(hil, 'collect') as collect, \
                BenchLock(self.args.lock_path) as lock:
            with self.assertRaisesRegex(ValueError, 'generic image is ESP32-S3 only'):
                hil.Run(self.args, self.run, report).execute(lock)
        collect.assert_not_called()
        device.assert_not_called()

    def test_an_f411_board_is_not_a_hil_board(self):
        args = Namespace(board='f411', inventory=None)
        for kind in ('esp32s3', 'h723', 'f411'):
            board = Namespace(main=Namespace(kind=kind))
            with self.subTest(kind=kind), patch.object(hil, 'inventory_for_args', return_value=board):
                if kind == 'f411':
                    with self.assertRaisesRegex(ValueError, 'bench_fw.py f411'):
                        hil.selected_kind(args)
                else:
                    self.assertEqual(hil.selected_kind(args), kind)

    def test_nightly_builds_normal_on_r8_xip_then_runs_normal_cases_on_generic(self):
        self.args.suite = 'nightly'
        cases = [dict(nodeid=f'test_{name}.py::test_{name}', needs=['bare'], image=image, drives=[],
                      checklist=[], targets=['bench'], pool=None)
                 for name, image in (('core', 'normal'), ('ota', 'normal'), ('stall', 'bench'), ('uart_comm', 'hil-app'))]
        report = {'bench': {}, 'boards': {}, 'tests': [], 'run': {}, 'errors': [], 'stacks': {}, 'restore': {}}
        (self.run / 'cli.exe').touch()
        builds, groups, flashed = [], [], []
        sha = {name: name[0] * 64 for name in hil.RUN_IMAGES}

        def fake_build(mode, logfile, image=None):
            builds.append((logfile.name, mode, image))
            return hil.bench_fw.AppImage(self.run / 'x.bin', 'x' * 64, 'v', 'drivelink_v2')

        def fake_image(path):
            name = Path(path).stem
            if name == 'ota-candidate':
                return hil.bench_fw.AppImage(Path(path), 'c' * 64, 'f9-candidate', 'drivelink_v2')
            return hil.bench_fw.AppImage(Path(path), sha[name], 'v', 'drivelink_v2')

        def fake_pytest(argv, logfile, **kwargs):
            if '--collect-only' in argv:
                write_json(Path(argv[argv.index('--hil-collect') + 1]), cases)
                return 0
            dest = logfile.parent
            nodes = [Path(arg).name for arg in argv if arg.endswith(tuple(c['nodeid'] for c in cases))]
            if dest.name == 'generic-initial':  # fails once on generic, then passes on the rerun
                phases = [{'phase': p, 'outcome': 'failed' if p == 'call' else 'passed', 'duration_s': 0.1}
                          for p in ('setup', 'call', 'teardown')]
                groups.append((dest.name, argv[argv.index('--image') + 1], argv[argv.index('--firmware') + 1],
                               argv[argv.index('--image-sha') + 1][0], '--ota-baseline' in argv, nodes))
                (dest / 'junit.xml').touch()
                write_json(dest / 'session.json', {'results': {n: phases for n in nodes}, 'guard_errors': {}})
                write_json(dest / 'deferred.json', {'deferred': []})
                return 1
            groups.append((dest.name, argv[argv.index('--image') + 1],
                           argv[argv.index('--firmware') + 1] if '--firmware' in argv else None,
                           argv[argv.index('--image-sha') + 1][0], '--ota-baseline' in argv, nodes))
            (dest / 'junit.xml').touch()
            phases = [{'phase': p, 'outcome': 'passed', 'duration_s': 0.1} for p in ('setup', 'call', 'teardown')]
            write_json(dest / 'session.json', {'results': {node: phases for node in nodes}, 'guard_errors': {}})
            write_json(dest / 'deferred.json', {'deferred': []})
            return 0

        board = {'elf_sha256': 'n' * 64, 'running_slot': 0}
        flash = Mock()

        def write(slot, image):
            flashed.append(image.elf_sha[0])
            board['elf_sha256'] = image.elf_sha
        flash.write.side_effect = write
        with self.fake_bench(None, board, build=fake_build, image=fake_image, pytest=fake_pytest) as fakes, \
                patch.object(hil, 'open_ready', return_value=(Mock(), None)), \
                patch.object(hil.bench_fw, 'SlotFlash', return_value=flash), \
                BenchLock(self.args.lock_path) as lock:
            runner = hil.Run(self.args, self.run, report)
            runner.execute(lock)
        # The recovery record and the restore name the r8-xip normal build and the image of the OTA case.
        self.assertEqual((runner.recovery['normal_sha'], runner.recovery['ota_sha']), (sha['normal'], 'c' * 64))
        self.assertEqual(fakes.restore.call_args.kwargs['ota_sha'], 'c' * 64)
        # normal and bench are r8-xip builds, generic is the normal firmware on the generic image.
        self.assertEqual(builds, [('build-normal.log', 'normal', 'r8-xip'), ('build-bench.log', 'bench', 'r8-xip'),
                                  ('build-hil-app.log', 'hil-app', None),
                                  ('build-generic.log', 'normal', 'generic'),
                                  ('build-ota-candidate.log', 'ota-image', 'r8-xip')])
        self.assertIn((hil.bench_fw.partition_table('r8-xip'), 'partition-table.bin'), fakes.copies)
        # The full suite on r8-xip, then the normal-image case on generic; OTA only from r8-xip.
        self.assertEqual(groups, [
            ('normal-initial', 'normal', 'r8-xip', 'n', True, ['test_core.py::test_core', 'test_ota.py::test_ota']),
            ('bench-initial', 'bench', 'r8-xip', 'b', False, ['test_stall.py::test_stall']),
            ('hil-app-initial', 'hil-app', None, 'h', False, ['test_uart_comm.py::test_uart_comm']),
            ('generic-initial', 'normal', 'generic', 'g', False, ['test_core.py::test_core']),
            ('generic-rerun-1', 'normal', 'generic', 'g', False, ['test_core.py::test_core']),
        ])
        self.assertNotIn('r2-xip', [group[2] for group in groups])
        self.assertEqual(flashed, ['b', 'h', 'g'])
        self.assertEqual([(row['id'], row['image'], row['verdict']) for row in report['tests']], [
            ('test_core.py::test_core', 'normal', 'pass'),
            ('test_core.py::test_core', 'generic', 'pass-after-rerun'),
            ('test_ota.py::test_ota', 'normal', 'pass'), ('test_ota.py::test_ota', 'generic', 'deferred'),
            ('test_stall.py::test_stall', 'bench', 'pass'), ('test_uart_comm.py::test_uart_comm', 'hil-app', 'pass'),
        ])
        self.assertEqual([image['mode'] for image in report['boards']['main']['images']],
                         ['normal', 'bench', 'hil-app', 'generic'])
        # The board goes back to the r8-xip normal image.
        self.assertEqual(fakes.restore.call_args.args[3].elf_sha, sha['normal'])

    def write_report(self, run_id, *, sha='1' * 40, suite='nightly', verdict='pass', dirty=False,
                     images=('normal', 'bench', 'hil-app', 'generic'), generic_verdict='pass', kind=None,
                     only=None, extra=(), restored=True):
        directory = self.run / run_id
        directory.mkdir()
        (directory / 'pytest.log').touch()
        tests = [dict(id='test_core.py::test_core', image='normal', verdict=verdict, evidence=['pytest.log']),
                 dict(id='test_core.py::test_core', image='generic', verdict=generic_verdict, evidence=[]),
                 *extra]
        run = dict(id=run_id, suite=suite, started='2026-12-14', ended='2026-12-14', git={'sha': sha, 'dirty': dirty},
                   only=only)
        if kind:
            run['board_kind'] = kind
        write_json(directory / 'report.json', {
            'schema': 1, 'verdict': verdict, 'errors': [], 'stacks': {}, 'run': run, 'tests': tests,
            'boards': {'main': {'images': [dict(mode=mode, elf_sha='a' * 64) for mode in images]}},
            'restore': dict(attempted=True, image='normal', image_verified=restored, layout_verified=True,
                            disarmed=True, bench_refused=True),
            'artifacts': ['pytest.log']})

    def test_release_check_needs_a_clean_passing_nightly_on_both_images(self):
        sha = '1' * 40
        self.assertEqual(hil.release_check(sha, self.run), (None, 'no nightly report for 111111111111'))
        self.write_report('20261214-010000-a', suite='bare')
        self.write_report('20261214-020000-b', sha='2' * 40, images=('normal',), generic_verdict='deferred')
        self.write_report('20261214-030000-c', kind='h723')
        self.write_report('20261214-040000-d', images=('normal', 'bench', 'hil-app'), generic_verdict='deferred')
        self.write_report('20261214-050000-e', dirty=True)
        self.write_report('20261214-060000-f', verdict='fail', generic_verdict='fail')
        (self.run / '20261214-070000-g').mkdir()
        (self.run / '20261214-070000-g' / 'report.json').write_text('{}', encoding='utf-8')  # unreadable
        self.write_report('20261214-071000-i', only='test_core')
        self.write_report('20261214-072000-j', restored=False)
        ota = dict(id='test_ota.py::test_ota_round_trip', image='normal', verdict='pass', evidence=[])
        self.write_report('20261214-073000-k', extra=(ota, dict(id='test_x.py::test_x', image='normal',
                                                                verdict='pass', evidence=[])))
        run_id, reason = hil.release_check(sha, self.run)
        self.assertIsNone(run_id)
        self.assertEqual(reason.split('; '), [
            '20261214-073000-k: passed on r8-xip but not on generic: test_x.py::test_x',
            '20261214-072000-j: invalid report: passing report lacks verified normal restoration',
            "20261214-071000-i: filtered nightly (-k 'test_core')",
            '20261214-060000-f: fail', '20261214-050000-e: run from a checkout with uncommitted changes',
            '20261214-040000-d: no passing case on generic'])
        # The OTA case passes on r8-xip only.
        self.write_report('20261214-074000-l', extra=(ota,))
        self.assertEqual(hil.release_check(sha, self.run), ('20261214-074000-l', None))
        self.write_report('20261214-080000-h', verdict='pass-after-rerun')
        self.assertEqual(hil.release_check(sha, self.run), ('20261214-080000-h', None))

        stdout = io.StringIO()
        with redirect_stdout(stdout), patch.object(hil, 'output', return_value=sha):
            self.assertEqual(hil.main(['release-check', 'v1.2.3', '--lock-path', str(self.args.lock_path)]), 0)
            self.assertEqual(hil.main(['release-check', '--lock-path', str(self.args.lock_path)]), 0)
        self.assertIn('nightly 20261214-080000-h passed on r8-xip and generic at 111111111111', stdout.getvalue())
        stdout = io.StringIO()
        with redirect_stdout(stdout), patch.object(hil, 'output', return_value='2' * 40):
            self.assertEqual(hil.main(['release-check', '--lock-path', str(self.args.lock_path)]), 1)
        self.assertIn('no passing case on generic', stdout.getvalue())

    def test_generic_cli_flag_and_affected_selection(self):
        with redirect_stderr(io.StringIO()):
            for argv in (['run', '--suite', 'fixture', '--generic'], ['run', '--suite', 'aux-pair', '--generic'],
                         ['run', '--affected', 'origin/main', '--generic']):
                with self.subTest(argv=argv), self.assertRaises(SystemExit):
                    hil.main(argv)
        seen = []
        selection = dict(base='origin/main', worktree=False, suite='bare-bench', only=None, generic=True,
                         files=['tools/bench_fw.py'], matched=['tools/bench_fw.py'], notes=[], reason='1 file')
        with patch.object(hil, 'select_affected', return_value=selection), \
                patch.object(hil, 'run_with_report', side_effect=lambda args, *a, **k: seen.append(args) or 0):
            self.assertEqual(hil.main(['run', '--affected', 'origin/main', '--lock-path', str(self.args.lock_path)]), 0)
        self.assertEqual((seen[0].suite, seen[0].generic), ('bare-bench', True))
        stdout = io.StringIO()
        with patch.object(hil, 'select_affected', return_value=selection), redirect_stdout(stdout):
            self.assertEqual(hil.main(['affected', 'origin/main']), 0)
        self.assertIn('generic: bare cases also run on generic', stdout.getvalue())
        stdout = io.StringIO()
        h723 = dict(selection, generic=False)
        with patch.object(hil, 'select_affected', return_value=h723), redirect_stdout(stdout):
            self.assertEqual(hil.main(['affected', 'origin/main', '--board', 'h723',
                                       '--inventory', str(self.inventory.path)]), 0)
        self.assertNotIn('generic', stdout.getvalue())
        # --generic is refused for the H723 before the lock or a report folder.
        with redirect_stderr(io.StringIO()), patch.object(hil, 'BenchLock') as lock:
            self.assertEqual(hil.main(['run', '--board', 'h723', '--generic', '--inventory', str(self.inventory.path),
                                       '--lock-path', str(self.args.lock_path)]), hil.EXIT['error'])
        lock.assert_not_called()

    def test_harness_firmware_choices_are_the_s3_images(self):
        import ast
        import s3_images
        tree = ast.parse((hil.HIL / 'conftest.py').read_text(encoding='utf-8'))
        value = next(node.value for node in tree.body if isinstance(node, ast.Assign)
                     and any(getattr(t, 'id', None) == 'VALID_FIRMWARE' for t in node.targets))
        self.assertEqual(set(ast.literal_eval(value)), set(s3_images.IMAGES))
        self.assertEqual({build.firmware for build in hil.S3.images.values() if build.firmware}, {'r8-xip', 'generic'})


if __name__ == '__main__':
    unittest.main()
