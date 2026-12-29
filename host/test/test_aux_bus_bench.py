"""Exercise bench layout recovery with an offline CLI fake."""

from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import aux_bus_bench as bench
from bench import h723_pins, load_inventory
from bench.boards import adapter
from bench.inventory import FIXTURE_ROLE_PINS
from bench.tests.fakes import (BenchCli, bench_text, harness_moved, held_locks, private_bench, private_locks,
                               with_bare_roles)


S3 = {'board': adapter('esp32s3'), 'pins': bench.S3_PINS}
S3_LAYOUTS = bench.layouts_for(**S3)


def bench_file(directory, *wired):
    """The example bench file with the H723's bare roles declared and these harnesses wired."""
    path = Path(directory).resolve() / 'bench.local.toml'  # the long form of a Windows 8.3 folder name
    path.write_text(with_bare_roles(bench_text(*wired)), encoding='utf-8')
    return path


def setUpModule():
    unittest.enterModuleContext(private_bench())


class RecoveryTest(unittest.TestCase):
    def test_configure_separates_pending_modules_and_live_rate(self):
        writes = []

        def cli(op, *args):
            if op == 'add':
                return {'instance': 0}
            self.assertEqual(op, 'set')
            writes.append(args)

        def assignments(_cli, type_id, instance, **params):
            return [f'{type_id}:{instance}:{name}={value}' for name, value in params.items()]

        with patch.object(bench, 'assignments', assignments):
            _, _, _, config = bench.configure(cli, S3_LAYOUTS[0], 0)
        self.assertEqual(writes, [tuple(config[:-1]), ('5:0:1=500',)])

    def test_each_transport_runs_in_isolation_and_restores_before_the_next(self):
        cli = BenchCli()
        checked = []

        def check(device, layout, loop, group, bus, node):
            key = layout[1]
            labels = {(row['type'], row['label']) for row in device.running if row['type'] != 5}
            self.assertEqual(labels, set(bench.devices(layout)))
            self.assertEqual(group, 0)
            checked.append(key)
            return []

        with tempfile.TemporaryDirectory() as directory:
            record = Path(directory) / 'recovery.json'
            with patch.object(bench.saved, 'preflight', cli.preflight), patch.object(
                    bench, 'configure', lambda device, layout, loop: device.setup_layout(layout, loop)), patch.object(
                    bench, 'check', check):
                bench.run(cli, None, record, **S3)
            self.assertFalse(record.exists())
        self.assertEqual(checked, ['spi', 'i2c'])
        self.assertEqual(cli.running, cli.original)
        self.assertEqual(cli.values, cli.original_values)

    def test_layouts_take_their_units_from_the_board_and_share_boot0_and_reset(self):
        spi, i2c = S3_LAYOUTS
        self.assertEqual(spi[5], dict(sclk=12, mosi=11, miso=13, cs0=10, unit=2, clock_hz=1_000_000, nrst=15, boot0=14))
        self.assertEqual(i2c[5], dict(sda=4, scl=5, unit=0, clock_hz=400_000, nrst=15, boot0=14))
        h723 = adapter('h723')
        with tempfile.TemporaryDirectory() as directory:
            roles = load_inventory(bench_file(directory), 'h723').harness.roles
        spi, i2c = bench.layouts_for(h723, roles)
        self.assertEqual(spi[:5], S3_LAYOUTS[0][:5])
        self.assertEqual(i2c[:5], S3_LAYOUTS[1][:5])
        self.assertEqual(spi[5], dict(sclk=0x4C, mosi=0x4E, miso=0x4D, cs0=0x24, unit=4, clock_hz=1_000_000,
                                      nrst=0x25, boot0=0x23))
        self.assertEqual(i2c[5], dict(sda=0x1B, scl=0x1A, unit=2, clock_hz=400_000, nrst=0x25, boot0=0x23))

    def test_the_aux_harness_needs_no_boot0(self):
        """aux_hil_bench.py runs the bare case on the harness pins before it is wired."""
        pins = {role: h723_pins.code(pin) for role, pin in h723_pins.AUX_HARNESS.items()}
        spi, i2c = bench.layouts_for(adapter('h723'), pins)
        self.assertEqual((spi[5]['unit'], i2c[5]['unit']), (2, 1))
        self.assertNotIn('boot0', spi[5])
        with self.assertRaisesRegex(ValueError, 'no I2C unit'):
            bench.layouts_for(adapter('h723'), dict(pins, aux_scl=pins['aux_sda'], aux_sda=pins['aux_scl']))

    def test_main_args_take_the_h723_port_and_pins_from_the_inventory(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(bench_file(directory))}):
            inventory = bench_file(directory)
            args = bench.main_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(inventory),
                                    '--confirm-bare-board'])
            self.assertEqual(args.pins, {role: h723_pins.code(pin) for role, pin in (
                ('aux_sclk', 'PE12'), ('aux_miso', 'PE13'), ('aux_mosi', 'PE14'), ('aux_cs0', 'PC4'),
                ('aux_scl', 'PB10'), ('aux_sda', 'PB11'), ('aux_nrst', 'PC5'), ('aux_boot0', 'PC3'))})
            self.assertEqual(args.inventory.main.protocol.usb_serial, '0123456789ABCDEF01234567')
            for extra in (['--endpoint', 'serial://COM9'], ['--board', 'main']):
                with self.subTest(extra=extra), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                    bench.main_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(inventory),
                                     '--confirm-bare-board', *extra])
            inventory.write_text(inventory.read_text(encoding='utf-8').replace('aux_nrst = "PC5"', '', 1), encoding='utf-8')
            self.assertIn('declare aux_nrst in [boards.h723.harness.roles]',
                          self.refusal('--main', 'h723', '--inventory', str(inventory), '--confirm-bare-board'))
            # A restore needs no pin.
            self.assertIsNone(self.refusal('--main', 'h723', '--inventory', str(inventory), '--restore', 'copy.json'))
            self.assertEqual(bench.main_args(['--cli', 'cli', '--confirm-bare-board']).endpoint, 'serial://COM3')
            for argv in (['--cli', 'cli'], ['--cli', 'cli', '--confirm-bare-board', '--endpoint', 'vdev://x']):
                with self.subTest(argv=argv), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                    bench.main_args(argv)

    def refusal(self, *argv):
        """What the parser says to a command, or None when it takes it."""
        with redirect_stderr(StringIO()) as errors:
            try:
                bench.main_args(['--cli', 'cli', *argv])
            except SystemExit:
                return errors.getvalue()
        return None

    def test_the_bare_case_is_refused_on_the_pins_of_a_wired_harness(self):
        """Whatever was confirmed; only `--restore` drives nothing (hw_tests/D-53). The roles of the example are clear of
        both harnesses, so one is moved onto harness A."""
        with tempfile.TemporaryDirectory() as directory:
            for wired in ((), ('fixture',), ('a',)):
                path = bench_file(directory, *wired)
                text = path.read_text(encoding='utf-8')
                for role in ('PC5', 'PD10'):
                    path.write_text(text.replace('"PC5"', f'"{role}"'), encoding='utf-8')
                    for main in ('h723', 's3'):
                        argv = ['--main', main, '--inventory', str(path)]
                        with self.subTest(wired=wired, role=role, main=main):
                            found = self.refusal(*argv, '--confirm-bare-board')
                            if (wired, role, main) == (('a',), 'PD10', 'h723'):
                                self.assertIn("wired-pin: PD10 of h723 on the wired harness 'a'", found)
                            else:
                                self.assertIsNone(found)
                            self.assertIsNone(self.refusal(*argv, '--restore', 'record.json'))

    def test_the_s3_bare_case_reads_the_bench_file_if_there_is_one(self):
        with tempfile.TemporaryDirectory() as directory:
            path = bench_file(directory, 'fixture')
            gone = Path(directory) / 'gone.toml'
            # No harness of the S3 reaches the aux pins today, so one is made up.
            with patch.dict(FIXTURE_ROLE_PINS['esp32s3'], servo=12):
                path.write_text(path.read_text(encoding='utf-8').replace('servo = 16', 'servo = 12'), encoding='utf-8')
                self.assertIn('GPIO12 of main', self.refusal('--confirm-bare-board', '--inventory', str(path)))
                with patch.object(bench, 'inventory_path', return_value=path), \
                        patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(path)}):
                    self.assertIn('GPIO12 of main', self.refusal('--confirm-bare-board'))
            with patch.object(bench, 'inventory_path', return_value=gone):
                self.assertIsNone(self.refusal('--confirm-bare-board'))  # nothing declares a harness
            self.assertIn('bench inventory', self.refusal('--confirm-bare-board', '--inventory', str(gone)))
            path.write_text('[bench]\n', encoding='utf-8')
            self.assertIn('bench inventory', self.refusal('--confirm-bare-board', '--inventory', str(path)))

    def test_the_configured_inventory_is_the_default(self):
        with tempfile.TemporaryDirectory() as directory:
            inventory = bench_file(directory)
            with patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(inventory)}):
                args = bench.main_args(['--cli', 'cli', '--main', 'h723', '--confirm-bare-board'])
            self.assertEqual(args.inventory.path, inventory)

    def test_arm_blockers_include_only_active_arm_interlocks(self):
        def cli(op):
            return {
                'codes': [{'source': 1, 'code': 2, 'flags': 2}, {'source': 1, 'code': 3, 'flags': 4},
                          {'source': 1, 'code': 4, 'flags': 2}, {'source': 1, 'code': 5, 'flags': 1}],
                'diag-entries': [{'source': 1, 'code': 2, 'state': 3, 'instance': 8},
                                 {'source': 1, 'code': 3, 'state': 2, 'instance': 9},
                                 {'source': 1, 'code': 4, 'state': 1, 'instance': 9},
                                 {'source': 1, 'code': 5, 'state': 3, 'instance': 9}],
            }[op]

        self.assertEqual(bench.arm_blockers(cli), {(1, 2, 8), (1, 3, 9)})


class LockTest(unittest.TestCase):
    """A run and --restore hold the lock of the board they use (hw_tests/D-55)."""

    def setUp(self):
        self.directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.inventory = bench_file(self.directory)
        self.enterContext(patch.dict('os.environ', {**private_locks(self.directory),
                                                    'DRIVELINK_BENCH_INVENTORY': str(self.inventory)}))
        self.record = self.directory / 'layout.json'
        _, snapshot = BenchCli().preflight(None)
        bench.saved.save_recovery(self.record, snapshot)

    def main(self, *extra, h723):
        """main() with the board access replaced; the locks held during it."""
        held = []

        def access(*_args, **_kwargs):
            held.append(held_locks(self.directory))

        target = ('--main', 'h723', '--inventory', str(self.inventory)) if h723 else ()
        with patch.object(bench, 'run', side_effect=access), patch.object(bench.saved, 'restore', side_effect=access):
            bench.main(['--cli', 'cli', *target, *extra])
        self.assertEqual(held_locks(self.directory), set())
        return held

    def test_a_run_ends_the_confirmation_of_a_harness_that_was_moved(self):
        for h723 in (True, False):
            with self.subTest(h723=h723), harness_moved(self.inventory), redirect_stderr(StringIO()):
                try:
                    self.main('--confirm-bare-board', h723=h723)
                except SystemExit:  # the H723's bare pins are on harness A
                    self.assertTrue(h723)

    def test_a_run_and_a_restore_hold_only_their_own_board(self):
        for h723, lock in ((False, 'bench.lock'), (True, 'bench-h723.lock')):
            with self.subTest(lock=lock):
                self.assertEqual(self.main('--confirm-bare-board', h723=h723), [{lock}])
                record = self.directory / 'copy.json'
                record.write_bytes(self.record.read_bytes())
                self.assertEqual(self.main('--restore', str(record), h723=h723), [{lock}])
                self.assertFalse(record.exists())

    def test_a_pending_recovery_refuses_a_run_but_not_the_restore_by_hand(self):
        (self.directory / 'bench-h723-recovery.json').write_text('{}', encoding='utf-8')
        with self.assertRaisesRegex(RuntimeError, 'unresolved bench recovery'):
            self.main('--confirm-bare-board', h723=True)
        self.assertEqual(self.main('--confirm-bare-board', h723=False), [{'bench.lock'}])
        self.assertEqual(self.main('--restore', str(self.record), h723=True), [{'bench-h723.lock'}])

    def test_a_failed_h723_restore_names_the_board_without_its_port(self):
        with patch.object(bench.saved, 'restore', side_effect=RuntimeError('no port')), \
                redirect_stderr(StringIO()) as errors, self.assertRaisesRegex(RuntimeError, 'no port'):
            bench.main(['--cli', 'cli', '--main', 'h723', '--inventory', str(self.inventory),
                        '--restore', str(self.record)])
        for word in ('--main', 'h723', '--inventory', self.inventory.name, '--board', '--restore'):
            self.assertIn(word, errors.getvalue())
        self.assertNotIn('--endpoint', errors.getvalue())
        self.assertTrue(self.record.exists())


if __name__ == '__main__':
    unittest.main()
