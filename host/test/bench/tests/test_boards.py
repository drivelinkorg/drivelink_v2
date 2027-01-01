"""Tests for bench.boards."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

from bench import load_inventory
from bench.boards import ADAPTERS, CAPABILITIES, Board, adapter, exclusion
from bench.cli import CdcDevice, Device
from bench.fixture import Capability
from bench.ledger import Ledger
from bench.lock import board_lock_path, recovery_path
from bench.safety import check_identity

ROOT = Path(__file__).resolve().parents[4]
EXAMPLE_TOML = ROOT / 'docs' / 'bench.example.toml'


class BoardsTest(unittest.TestCase):
    def test_every_adapter_is_complete(self):
        for kind, board in ADAPTERS.items():
            with self.subTest(kind=kind):
                self.assertEqual(board.kind, kind)
                self.assertLessEqual(board.capabilities, set(CAPABILITIES))
                self.assertEqual(next(iter(board.images)), 'normal')  # what a run restores
                self.assertLessEqual(set(board.stack_images), set(board.images))
                self.assertTrue((ROOT / 'host/test/hil' / board.stack_baseline).is_file())
                lock = Path(tempfile.gettempdir()) / 'mine.lock'
                with patch.dict('os.environ', {board.lock_env: str(lock)}):
                    self.assertEqual(board_lock_path(kind).name, 'mine.lock')
                self.assertTrue(recovery_path(lock, kind).name.endswith('-recovery.json'))
        self.assertEqual(set().union(*(board.capabilities for board in ADAPTERS.values())), set(CAPABILITIES))
        with self.assertRaisesRegex(ValueError, "no main board adapter for 'f411'"):
            adapter('f411')

    def test_the_values_that_guard_a_board(self):
        self.assertEqual([board.target for board in ADAPTERS.values()], ['s3', 'h723'])
        names = ('checks_identity', 'checks_every_case', 'reboot_before_tests', 'drives_only_bare',
                 'logical_slot', 'keeps_port', 'recovery_cases', 'conformance_target', 'lock_env')
        for kind, identity, values in (
                ('esp32s3', (1, 2, 1, 1, 'esp32s3'),
                 (False, False, False, False, False, True, None, 'bench', 'DRIVELINK_BENCH_LOCK')),
                ('h723', (3, 1, 4, 2, 'stm32h723'),
                 (True, True, True, True, True, False, 'test_h723_recovery.py::', 'h723',
                  'DRIVELINK_H723_BENCH_LOCK'))):
            board, found = adapter(kind), adapter(kind).identity
            with self.subTest(kind=kind):
                self.assertEqual({name: getattr(board, name) for name in names}, dict(zip(names, values, strict=True)))
                self.assertEqual((found.mcu, found.cores, found.board, found.transport, found.image), identity)
        self.assertEqual(adapter('esp32s3').fixture_capabilities, Capability(0))
        self.assertEqual(adapter('h723').fixture_capabilities, Capability.H723_RESET | Capability.H723_SIGNALS)
        self.assertIn('CDC port unavailable', adapter('h723').missing_port_note)

    def test_the_limits_of_the_shared_cases(self):
        s3, h723 = adapter('esp32s3'), adapter('h723')
        self.assertGreater(s3.min_capture_bytes, 32 * 1024)  # the fallback without PSRAM
        mmap = json.loads((ROOT / 'firmware/targets/stm32h723/memory_map.json').read_text(encoding='utf-8'))
        self.assertEqual(h723.min_capture_bytes, mmap['capture_ring_bytes'])
        self.assertEqual(h723.fixed_tasks - s3.fixed_tasks, {'usb_service', 'watchdog'})
        self.assertEqual(s3.fixed_tasks - h723.fixed_tasks, set())
        self.assertEqual([(board.stall_ms, board.status_during_stall) for board in (s3, h723)], [(2000, True), (500, False)])
        self.assertEqual((s3.source_pairs, h723.source_pairs), (8, 6))
        self.assertEqual(s3.one_reset_s, 8.0)
        self.assertEqual(h723.one_reset_s, 8.0)
        for board in ADAPTERS.values():
            self.assertEqual(board.status_during_stall, board.identity.cores > 1)
            self.assertTrue(board.status_during_stall or board.stall_ms < 1000)  # the watchdog of a one-core board

    def test_measured_fixture_wiring_and_tolerances(self):
        s3, h723 = adapter('esp32s3'), adapter('h723')
        self.assertEqual(s3.fixture_profile.quad_pins, (9, 10))
        self.assertEqual(h723.fixture_profile.quad_pins, (14, 15))
        self.assertEqual(
            [(p.pwm_chan, p.dir_chan, p.servo_chan, p.extra_pwm_chan)
             for p in (s3.fixture_profile, h723.fixture_profile)],
            [(0, 1, 2, None), (4, 5, 6, 7)],
        )
        self.assertEqual(s3.fixture_profile.pwm_duty_tolerance(20_000), 0.01)
        self.assertEqual(s3.fixture_profile.pwm_duty_tolerance(200_000), 0.02)
        self.assertEqual(h723.fixture_profile.pwm_duty_tolerance(200_000), 0.01)
        self.assertEqual(s3.fixture_servo_units(16), ('14=0', '15=0'))
        self.assertEqual(h723.fixture_servo_units('PA3'), ('14=15',))

    def test_s3_pool_pins_avoid_the_pins_with_another_use(self):
        taken = {0, 3, 45, 46, 8, 9, 38, 48, 19, 20, 43, 44, *range(26, 38)}
        for name in ('mcpwm', 'ledc'):
            self.assertFalse(taken & set(adapter('esp32s3').pools[name]))

    def test_the_device_follows_the_h723_port_and_keeps_the_s3_port(self):
        s3 = adapter('esp32s3').device('cli', load_inventory(EXAMPLE_TOML).main, 'COM99')
        self.assertIs(type(s3), Device)
        self.assertEqual(s3.endpoint, 'serial://COM99')
        self.assertIsNone(s3.baud)
        inventory = load_inventory(EXAMPLE_TOML, 'h723')
        h723 = adapter('h723').device('cli', inventory.main, 'COM99', inventory=inventory)
        self.assertIsInstance(h723, CdcDevice)
        self.assertIsNone(h723.endpoint)  # resolved for each command
        self.assertEqual(h723.baud, adapter('h723').raw_baud)

    def test_identity_refuses_the_other_main(self):
        info = dict(device_id='02444C010203', firmware_version='0.3', mcu_kind=1, board_id=1)
        check_identity(info, '02444c010203')
        with self.assertRaisesRegex(RuntimeError, 'expected a WeAct MiniSTM32H723'):
            check_identity(info, '02444c010203', 'h723')

    def test_only_the_h723_has_recovery_cases(self):
        recovery = adapter('h723').recovery_cases + 'test_x'
        self.assertTrue(adapter('h723').is_recovery(recovery))
        self.assertFalse(adapter('h723').is_recovery('test_fixture.py::test_fixture_pwm'))
        self.assertFalse(adapter('esp32s3').is_recovery(recovery))

    def test_exclusion_names_the_capability_or_the_gap(self):
        ledger = Ledger(gaps={'h723': {'A': 'T8'}})
        case = dict(capabilities=(), checklist=('A',), image='normal')
        self.assertIsNone(exclusion(adapter('esp32s3'), case, ledger))
        self.assertEqual(exclusion(adapter('h723'), case, ledger), 'not on h723 yet: T8')
        self.assertEqual(exclusion(adapter('h723'), dict(case, capabilities=('two-cores',)), ledger),
                         'h723 has no two-cores')
        self.assertEqual(exclusion(adapter('h723'), dict(case, image='hil-app'), Ledger()),
                         "h723 has no image 'hil-app'")

    def test_recovery_artifacts_that_differ_are_refused(self):
        for kind, names, message in (('esp32s3', ('partition-table.bin',), 'partition table differs'),
                                     ('h723', ('memory_map.json', 'normal.bin', 'loader.bin'), 'app or memory map')):
            for changed in names:
                with self.subTest(kind=kind, changed=changed), tempfile.TemporaryDirectory() as folder:
                    directory = Path(folder)
                    for name in names:
                        (directory / name).write_bytes(b'as built')
                    record = adapter(kind).artifacts(directory)
                    adapter(kind).check_artifacts(directory, record)
                    (directory / changed).write_bytes(b'changed')
                    with self.assertRaisesRegex(ValueError, message):
                        adapter(kind).check_artifacts(directory, record)

    def test_a_record_from_before_the_loader_was_kept_stays_valid(self):
        with tempfile.TemporaryDirectory() as folder:
            directory = Path(folder)
            for name in ('memory_map.json', 'normal.bin'):
                (directory / name).write_bytes(b'as built')
            record = adapter('h723').artifacts(directory)
            self.assertNotIn('loader_bin_sha', record)
            (directory / 'loader.bin').write_bytes(b'put there later')
            adapter('h723').check_artifacts(directory, record)

    def test_every_board_has_an_image_with_fault_injection(self):
        self.assertEqual({kind: board.images['bench'].mode for kind, board in ADAPTERS.items()},
                         {'esp32s3': 'bench', 'h723': 'crash'})
        self.assertEqual(adapter('esp32s3').crash_args(), [])
        self.assertEqual(adapter('h723').crash_args(), ['--panic-cause', '0x10000', '--watchdog-names-task'])

    def test_the_fixture_resets_an_h723_for_a_restore_only_when_allowed(self):
        board, flash, may_pulse = adapter('h723'), Mock(), Mock()
        with patch('bench.boards.h723_reach_dfu', return_value=True) as reach:
            for mutated, reset, pulsed in ((False, True, False), (True, False, False), (True, True, True)):
                self.assertEqual(board.reach_for_restore(flash, Mock(), Mock(), 'log', mutated=mutated, reset=reset,
                                                         may_pulse=may_pulse), pulsed)
                self.assertEqual(flash.allow_existing_dfu, mutated)
            reach.assert_called_once()
            self.assertIs(reach.call_args.args[3], may_pulse)
        self.assertFalse(Board().reach_for_restore(flash, Mock(), Mock(), 'log', mutated=True, reset=True, may_pulse=may_pulse))
        may_pulse.assert_not_called()  # `h723_reach_dfu` asks, just before a pulse
