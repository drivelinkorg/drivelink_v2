"""Exercise bench layout recovery with an offline CLI fake."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, call, patch

import aux_bus_bench as bench
from bench import h723_pins
from bench.tests.fakes import BenchCli


EXAMPLE_TOML = Path(__file__).resolve().parents[2] / 'docs' / 'bench.example.toml'


def h723_inventory(directory):
    """The example inventory with the H723's aux harness declared (D-166)."""
    text = EXAMPLE_TOML.read_text(encoding='utf-8')
    commented = text[text.index('# [boards.h723.harness.aux_roles]'):text.index('[boards.h723.equipment]')]
    declared = '\n'.join(line[2:] for line in commented.splitlines()) + '\n'
    path = Path(directory) / 'bench.local.toml'
    path.write_text(text.replace(commented, declared), encoding='utf-8')
    return path


class H723Cli(BenchCli):
    def __call__(self, op, *args):
        if op == 'types':
            return [*super().__call__(op, *args), {'type': bench.IMU, 'name': 'imu.bno055'}]
        return super().__call__(op, *args)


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
            _, _, _, config = bench.configure(cli, bench.LAYOUTS[0], 0)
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
                bench.run(cli, None, record)
            self.assertFalse(record.exists())
        self.assertEqual(checked, ['spi', 'i2c'])
        self.assertEqual(cli.running, cli.original)
        self.assertEqual(cli.values, cli.original_values)

    def test_h723_layouts_take_units_and_the_reset_line_from_the_harness_pins(self):
        pins = {role: h723_pins.code(pin) for role, pin in h723_pins.AUX_HARNESS.items()}
        spi, i2c = bench.h723_layouts(pins)
        self.assertEqual(spi[:5], bench.LAYOUTS[0][:5])
        self.assertEqual(i2c[:5], bench.LAYOUTS[1][:5])
        self.assertEqual(spi[5], dict(sclk=0x1D, mosi=0x1F, miso=0x1E, cs0=0x1C, unit=2, clock_hz=1_000_000,
                                      nrst=0x3A))
        self.assertEqual(i2c[5], dict(sda=0x19, scl=0x18, unit=1, clock_hz=400_000, nrst=0x3A))
        with self.assertRaisesRegex(ValueError, 'no I2C unit'):
            bench.h723_layouts(dict(pins, aux_scl=pins['aux_sda'], aux_sda=pins['aux_scl']))

    def test_h723_run_adds_the_imu_steps_each_restored_before_the_next(self):
        cli = H723Cli()
        steps = []

        def layout_check(device, layout, loop, group, bus, node):
            self.assertEqual(layout[5]['nrst'], 0x3A)
            steps.append(layout[1])
            return []

        def imu_step(name, labels):
            def step(device, loop, i2c):
                self.assertEqual(device.running, device.original)
                self.assertEqual(loop, 1)
                self.assertEqual((i2c['sda'], i2c['scl'], i2c['unit']), (0x19, 0x18, 1))
                device.pending += [dict(type=t, instance=0, loop=loop, label=label, state=1) for t, label in labels]
                device.reboot()
                steps.append(name)
                return {'step': name}
            return step

        with tempfile.TemporaryDirectory() as directory:
            record, report = Path(directory) / 'recovery.json', Path(directory) / 'report.json'
            with patch.object(bench.saved, 'preflight', cli.preflight), patch.object(
                    bench, 'configure', lambda device, layout, loop: device.setup_layout(layout, loop)), patch.object(
                    bench, 'check', layout_check), patch.object(
                    bench, 'imu_missing', imu_step('missing', bench.IMU_MISSING)), patch.object(
                    bench, 'imu_shared', imu_step('shared', bench.IMU_SHARED)):
                bench.run(cli, report, record, main='h723')
            self.assertFalse(record.exists())
            self.assertEqual(bench.json.loads(report.read_text())['imu'],
                             {'missing_sensor': {'step': 'missing'}, 'shared_unit': {'step': 'shared'}})
        self.assertEqual(steps, ['spi', 'i2c', 'missing', 'shared'])
        self.assertEqual(cli.running, cli.original)

    def test_h723_run_requires_the_imu_type(self):
        cli = BenchCli()
        with tempfile.TemporaryDirectory() as directory, patch.object(bench.saved, 'preflight', cli.preflight):
            with self.assertRaises(AssertionError):
                bench.run(cli, None, Path(directory) / 'recovery.json', main='h723')

    def test_imu_missing_expects_init_failed_and_a_refused_arm(self):
        instances = [{'type': bench.IMU, 'instance': 0, 'state': 2}]
        entries = [{'source': bench.IMU, 'code': bench.INIT_FAILED, 'instance': 0, 'state': 2, 'count': 1}]
        cli = Mock(side_effect=lambda op, *args, **kwargs: {
            'add': {'instance': 0}, 'instances': instances, 'diag-entries': entries,
            'arm': {'detail': 4}, 'status': {'arm_state': 0}}.get(op))
        i2c = dict(sda=0x19, scl=0x18, unit=1)
        with patch.object(bench, 'assignments', lambda *_a, **params: sorted(params)), redirect_stdout(StringIO()):
            result = bench.imu_missing(cli, 1, i2c)
            self.assertEqual(result['state'], 2)
            entries.clear()
            with self.assertRaisesRegex(AssertionError, 'InitFailed'):
                bench.imu_missing(cli, 1, i2c)
            instances[0]['state'] = 0
            with self.assertRaisesRegex(AssertionError, 'no sensor'):
                bench.imu_missing(cli, 1, i2c)
        self.assertIn(call('arm', code=5), cli.call_args_list)

    def test_imu_shared_expects_gpio_conflict_at_set_or_save(self):
        cli = Mock(side_effect=lambda op, *args: {'instance': 0})
        i2c = dict(sda=0x19, scl=0x18, unit=1)
        refused = (5, {'ok': False, 'data': {'detail': bench.GPIO_CONFLICT}})
        with patch.object(bench, 'assignments', lambda *_a, **params: sorted(params)), redirect_stdout(StringIO()):
            cli.outcome = Mock(return_value=refused)
            self.assertEqual(bench.imu_shared(cli, 1, i2c)['detail'], bench.GPIO_CONFLICT)
            cli.outcome = Mock(side_effect=[(0, {}), refused])
            self.assertEqual(bench.imu_shared(cli, 1, i2c)['detail'], bench.GPIO_CONFLICT)
            self.assertEqual(cli.outcome.call_args, call('save'))
            cli.outcome = Mock(side_effect=[(0, {}), (0, {})])
            with self.assertRaisesRegex(AssertionError, 'GpioConflict'):
                bench.imu_shared(cli, 1, i2c)
            cli.outcome = Mock(return_value=(5, {'data': {'detail': 22}}))
            with self.assertRaisesRegex(AssertionError, 'GpioConflict'):
                bench.imu_shared(cli, 1, i2c)

    def test_main_args_take_the_h723_port_and_pins_from_the_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            inventory = h723_inventory(directory)
            args = bench.main_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(inventory),
                                    '--confirm-bare-board'])
            self.assertEqual(args.pins['aux_nrst'], 0x3A)
            self.assertEqual(args.port.usb_serial, '0123456789ABCDEF01234567')
            for extra in (['--endpoint', 'serial://COM9'], ['--board', 'main']):
                with self.subTest(extra=extra), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                    bench.main_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(inventory),
                                     '--confirm-bare-board', *extra])
        self.assertEqual(bench.main_args(['--cli', 'cli', '--confirm-bare-board']).endpoint, 'serial://COM3')
        for argv in (['--cli', 'cli'], ['--cli', 'cli', '--confirm-bare-board', '--endpoint', 'vdev://x']):
            with self.subTest(argv=argv), redirect_stderr(StringIO()), self.assertRaises(SystemExit):
                bench.main_args(argv)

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


if __name__ == '__main__':
    unittest.main()
