"""Offline fixtures for Phase 7 report handling and layout recovery."""

from contextlib import contextmanager, redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

import aux_hil_bench as bench
from bench import PortSpec
from bench.cli import CdcDevice
from bench.lock import BenchLock, BenchLockError, board_lock_path
from bench.tests.fakes import BenchCli, bench_text, harness_moved, held_locks, private_bench, private_locks
from test_aux_bus_bench import bench_file


def setUpModule():
    unittest.enterModuleContext(private_bench())


class HilCli(BenchCli):
    def __call__(self, op, *args):
        if op == 'capture-status':
            return {'state': 'idle', 'configured': False}
        if op == 'status':
            return {'arm_state': 0, 'flags': 0}
        return super().__call__(op, *args)


class ConsoleTest(unittest.TestCase):
    def test_aux_stats_ignore_partial_lines_and_keep_sample_series(self):
        parsed = bench.parse_console(
            'driver: transfers=1 stack_free link=2048 stats=1030\n'
            'aux link: cyc_good=50 trips=0 latched=0 max_service_us=66\n'
            'aux control: ticks=800 missed=0 max_lateness_us=25 timer_errors=0\n'
            'aux driver: transfers=50 nss_falls=50 hal_open_fail=0 stack_free link=1500 stats=1200\n'
            'aux link: cyc_good=60 trips=1 latched=1 max_service_us=82\n'
            'aux control: ticks=900 missed=0 max_lateness_us=25 timer_err\n'
            'aux driver: transfers=60 hal_open_fail=0 stack_free link=1500'
        )
        self.assertEqual([s['trips'] for s in parsed['link']], [0, 1])
        self.assertEqual([s['transfers'] for s in parsed['driver']], [50])
        self.assertEqual(parsed['control'], [dict(ticks=800, missed=0, max_lateness_us=25, timer_errors=0)])

    def test_missing_or_small_stack_samples(self):
        with self.assertRaises(bench.Pending):
            bench.parse_console('aux link: cyc_good=50 max_service_us=66\n')
        cli = Mock(return_value=[{'name': 'main', 'free_bytes': 1024}, {'name': 'core_loop_0', 'free_bytes': 1400}])
        with self.assertRaisesRegex(RuntimeError, 'below gate'):
            bench.link_main_stacks(cli, ['core_loop_0'])


class EvidenceTest(unittest.TestCase):
    def test_event_log_ignores_only_partial_final_line(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'events.ndjson'
            path.write_text('{"ok":true,"data":{"timestamp_us":1}}\n{"ok":true,"data":', encoding='utf-8')
            self.assertEqual(bench.read_events(path), [{'timestamp_us': 1}])
            path.write_text('{"ok":false,"error":"serial"}\n', encoding='utf-8')
            with self.assertRaisesRegex(RuntimeError, 'serial'):
                bench.read_events(path)

    def test_record_runtime_is_sampled_one_tick_after_trigger(self):
        capture = dict(trigger_index=1, trigger_timestamp_us=10000, period_us=1000,
                       rows=[dict(typed_values=[40]), dict(typed_values=[42]), dict(typed_values=[64])])
        self.assertEqual(bench.record_tick_runtime(capture, 10032), 64)
        with self.assertRaisesRegex(RuntimeError, 'did not align'):
            bench.record_tick_runtime(capture, 12000)

    def test_missing_waveform_then_offline_review(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = SimpleNamespace(out=root, case='servo', transport='i2c', node=0x29, servo_mode='stop_pwm')
            report = dict(case='servo', transport='i2c', node=0x29, servo_mode='stop_pwm',
                          verdict='pending', restored=True, device_checks_complete=True)
            bench.write_json(root / 'report.json', report)
            with patch.object(bench, 'checkpoint', side_effect=bench.Pending('missing evidence')):
                with self.assertRaises(bench.Pending):
                    bench.measure_waveform(args, report)
            self.assertTrue((root / 'wave-template.json').is_file())
            measurement = bench.read_json(root / 'wave-template.json')
            measurement.update(trace='capture.csv', frequency_hz=50, command_us=1659, fallback_us=1500)
            bench.write_json(root / 'wave.json', measurement)
            self.assertEqual(bench.main(['--review', directory]), 2)
            (root / 'capture.csv').write_text('time_us,servo_gpio\n1,0\n', encoding='utf-8')
            self.assertEqual(bench.main(['--review', directory]), 1)
            measurement['fallback_us'] = 0
            bench.write_json(root / 'wave.json', measurement)
            self.assertEqual(bench.main(['--review', directory]), 0)
            self.assertEqual(bench.read_json(root / 'report.json')['verdict'], 'pass')

    def test_incomplete_device_run_cannot_pass_by_offline_review(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'report.json').write_text(json.dumps({'verdict': 'pending', 'restored': True}))
            with self.assertRaisesRegex(RuntimeError, 'completed, restored'):
                bench.main(['--review', directory])


class H723Inventory(unittest.TestCase):
    """`--main h723` against the example bench file with harness B wired: the S3 aux alone."""
    WIRED, AUX = 'b', ('--aux', 's3-aux')

    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        self.inventory = bench_file(directory, self.WIRED)
        text = self.inventory.read_text(encoding='utf-8')  # with the two optional lines of harness A, for recover
        self.inventory.write_text(text.replace('# aux_boot0', 'aux_boot0').replace('# aux_nrst', 'aux_nrst'),
                                  encoding='utf-8')
        self.enterContext(patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(self.inventory)}))
        self.out = Path(directory) / 'run'

    def parse(self, *extra):
        return bench.parse_args(['--cli', 'cli', '--main', 'h723', *self.AUX, '--inventory', str(self.inventory),
                                 '--out', str(self.out), *extra])

    def leave_out_motor_roles(self):
        text = self.inventory.read_text(encoding='utf-8')
        self.inventory.write_text(text[:text.index('[harness.b.h723.aux.s3-aux.motor_roles]')], encoding='utf-8')

    def run_report(self, *extra):
        """main() up to its first device step, for the report it writes."""
        with patch.object(bench, 'bench_locks'), patch.object(PortSpec, 'resolve', return_value='COM7'), \
                patch.object(bench, 'run', side_effect=bench.Pending('stop')), redirect_stdout(StringIO()):
            self.assertEqual(bench.main(['--cli', 'cli', '--main', 'h723', *self.AUX, '--inventory', str(self.inventory),
                                         '--out', str(self.out), *extra]), 2)
        return bench.read_json(self.out / 'report.json')

    def run_closed_loop_report(self):
        return self.run_report('--case', 'closed-loop', '--transport', 'spi')


class H723ArgsTest(H723Inventory):

    def refused(self, *extra):
        with self.subTest(extra=extra), redirect_stderr(StringIO()), self.assertRaises(SystemExit), \
                patch.object(PortSpec, 'resolve', return_value='COM7'):
            self.parse(*extra)

    def test_bare_case_takes_the_device_id_from_the_inventory(self):
        self.inventory = bench_file(self.out.parent, 'fixture')
        args = self.parse('--case', 'bare')
        self.assertEqual(args.device_id.upper(), '0123456789ABCDEF01234567')
        self.assertIsNone(args.aux_console)

    def test_the_bare_case_is_refused_on_the_pins_of_a_wired_harness(self):
        """Also with `--confirm-bare-board`, on both mains; `--restore` stays (hw_tests/D-53)."""
        for extra in ((), ('--confirm-bare-board',)):
            with redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
                self.parse('--case', 'bare', *extra)
            self.assertIn("PD10 of h723 on the wired harness 'b'", errors.getvalue())
            with patch.dict(bench.S3_PINS, aux_sclk=39), \
                    patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(bench_file(self.out.parent, 'fixture'))}), \
                    redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
                bench.parse_args(['--cli', 'cli', '--case', 'bare', '--out', str(self.out), *extra])
            self.assertIn("GPIO39 of main on the wired harness 'fixture'", errors.getvalue())
            self.inventory = bench_file(self.out.parent, 'b')
        args = bench.parse_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(self.inventory), '--restore', 'record.json'])
        self.assertEqual(args.restore, Path('record.json'))

    def test_a_case_with_an_aux_needs_its_harness_wired(self):
        self.inventory = bench_file(self.out.parent, 'fixture')
        with redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
            self.parse('--case', 'steady', '--transport', 'spi')
        self.assertIn('no wired harness of h723 has an aux of the kind s3-aux', errors.getvalue())

    def test_the_aux_is_named_and_has_the_lines_of_the_case(self):
        """Harness A has the F411 on both buses and the S3 aux on I2C alone, so nothing picks one (hw_tests/D-96)."""
        self.inventory = bench_file(self.out.parent, 'a')
        for main, extra, message in (
                (('--main', 'h723'), (), 'needs --aux f411 or s3-aux'),
                (('--main', 'h723'), self.AUX, 'steady needs aux_sclk and aux_mosi and aux_miso and aux_cs0 '
                                               'in the roles of s3-aux'),
                ((), ('--aux', 'f411'), '--aux f411 runs only with --main h723')):
            with self.subTest(message), redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
                bench.parse_args(['--cli', 'cli', *main, *extra, '--out', str(self.out), '--case', 'steady', '--transport', 'spi'])
            self.assertIn(message, errors.getvalue())
        with patch.object(PortSpec, 'resolve', return_value='COM7'):
            args = self.parse('--case', 'steady', '--transport', 'i2c')  # its reset line isn't wired there
        runner = bench.Bench(Mock(), args, {})
        self.assertEqual((list(args.h723_buses), runner.reset_line), (['i2c'], {}))

    def test_cases_take_buses_and_the_aux_console_from_the_inventory(self):
        with patch.object(PortSpec, 'resolve', return_value='COM7'):
            args = self.parse('--case', 'steady', '--transport', 'i2c', '--i2c-hz', '100000')
            self.assertEqual(args.aux_console, 'COM7')
            self.assertEqual(args.h723_buses['i2c'], dict(unit=1, sda=0x19, scl=0x18, clock_hz=100_000,
                                                          timeout_ms=20))
            self.assertEqual(args.h723_buses['spi']['unit'], 2)
            self.assertEqual(args.h723_pins['aux_nrst'], 0x3A)
            self.assertEqual(bench.loop_rate(args), 50)
            args = self.parse('--case', 'steady', '--transport', 'spi')
            self.assertEqual(bench.loop_rate(args), bench.TRANSPORTS['spi'][1])
            self.assertEqual(args.h723_buses['spi']['clock_hz'], bench.H723_SPI_HZ)

    def test_refusals(self):
        self.refused('--case', 'bare', '--endpoint', 'serial://COM3')
        self.refused('--case', 'bare', '--device-id', 'x')
        self.refused('--case', 'motor', '--transport', 'spi')
        self.refused('--case', 'steady', '--transport', 'spi', '--i2c-hz', '100000')
        self.refused('--case', 'bare', '--board', 'main')
        with redirect_stderr(StringIO()), self.assertRaises(SystemExit):
            bench.parse_args(['--cli', 'cli', '--case', 'bare', '--out', str(self.out), '--i2c-hz', '100000'])

    def test_motion_cases_need_the_declared_motor_roles(self):
        settings = self.out.parent / 'motor.json'
        settings.write_text('{}', encoding='utf-8')
        self.leave_out_motor_roles()
        self.refused('--case', 'closed-loop', '--transport', 'spi')
        self.refused('--case', 'motor', '--transport', 'spi', '--motor-settings', str(settings))
        self.inventory = bench_file(self.out.parent, 'b')
        with patch.object(PortSpec, 'resolve', return_value='COM7'):
            args = self.parse('--case', 'closed-loop', '--transport', 'spi')
            self.assertEqual(args.h723_motor_pins, dict(motor_pwm=0x30, motor_dir=0x31, encoder_a=0x47,
                                                        encoder_b=0x48))
            self.assertEqual(args.stack_bytes, 4096)
            args = self.parse('--case', 'closed-loop', '--transport', 'i2c', '--i2c-hz', '100000',
                              '--stack-bytes', '3072')
            self.assertEqual((bench.loop_rate(args), args.stack_bytes), (50, 3072))
            args = self.parse('--case', 'motor', '--transport', 'spi', '--motor-settings', str(settings))
            self.assertEqual(args.h723_motor_pins['encoder_b'], 0x48)
        # The I2C closed loop runs on the matched 100 kHz aux image; motor stays SPI only.
        self.refused('--case', 'closed-loop', '--transport', 'i2c')
        self.refused('--case', 'motor', '--transport', 'i2c', '--motor-settings', str(settings))

    def test_motion_reports_record_the_motor_roles_and_closed_pins(self):
        with patch.object(PortSpec, 'resolve', return_value='COM7'):
            args = self.parse('--case', 'closed-loop', '--transport', 'spi')
        report = {}
        with patch.object(bench, 'checkpoint') as checkpoint:
            bench.verify_wiring(args, report)
            self.assertIn('PD0 to aux GPIO1 PWM', report['wiring_confirmed'])
            self.assertIn('PE8 to aux GPIO7 encoder B', report['wiring_confirmed'])
            bench.confirm_closed_pins(args, report)
        self.assertIn('PD0 (aux GPIO1)', checkpoint.call_args.args[0])
        self.assertEqual(report['closed_pins_low'],
                         'PD0 (aux GPIO1), PD1 (aux GPIO2), PE7 (aux GPIO6), PE8 (aux GPIO7)')
        self.assertEqual(self.run_closed_loop_report()['motor_roles'],
                         dict(motor_pwm='PD0', motor_dir='PD1', encoder_a='PE7', encoder_b='PE8'))

    def test_s3_defaults_stay(self):
        args = bench.parse_args(['--cli', 'cli', '--case', 'bare', '--out', str(self.out)])
        self.assertEqual((args.main, args.endpoint, args.device_id), ('s3', bench.S3_ENDPOINT, bench.S3_DEVICE_ID))


class MovedHarnessTest(unittest.TestCase):
    def test_a_case_ends_the_confirmation_of_a_harness_that_was_moved(self):
        """These scripts run harness A without the runner, so they have to look too (hw_tests/D-48)."""
        with tempfile.TemporaryDirectory() as directory, patch('bench.inventory.find_port', return_value='COM5'):
            path = Path(directory) / 'bench.toml'
            path.write_text(bench_text(), encoding='utf-8')
            for main in ('h723', 's3'):
                with self.subTest(main=main), harness_moved(path):
                    aux = ('--aux', 'f411') if main == 'h723' else ()
                    bench.parse_args(['--cli', 'cli', '--main', main, *aux, '--inventory', str(path), '--transport', 'spi',
                                      '--case', 'steady', '--out', str(Path(directory) / 'out')])


class F411Inventory(H723Inventory):
    """The example inventory with harness A wired: the F411, and the S3 aux on the same I2C bus."""
    WIRED, AUX = 'a', ('--aux', 'f411')

    def refused(self, message, *extra):
        with self.subTest(extra=extra), redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
            self.parse(*extra)
        self.assertIn(message, errors.getvalue())


class F411AuxTest(F411Inventory):
    """The F411 aux on the H723's SPI2 harness (aux_controller 9c, aux_controller/D-12)."""

    def test_the_f411_aux_runs_spi_and_i2c_cases(self):
        args = self.parse('--case', 'steady', '--transport', 'spi')
        self.assertEqual((args.aux_kind, args.aux_console, args.node), ('f411', None, 0))
        self.assertEqual(args.aux_spec.usb_serial, '0123456789ABCDEF89ABCDEF')
        self.assertEqual(args.aux_spec.usb_id, (0x1209, 0x000F))
        # On I2C (aux_controller 9d) the F411 answers at 0x30 plus its straps (aux_controller/D-14), never the S3's 0x28/0x29.
        for case in ('steady', 'sda-held', 'i2c-abort', 'peer'):
            with self.subTest(case=case):
                args = self.parse('--case', case, '--transport', 'i2c')
                self.assertEqual((args.aux_kind, args.node, args.aux_spec.usb_serial),
                                 ('f411', 0x30, '0123456789ABCDEF89ABCDEF'))
        self.assertEqual(self.parse('--case', 'peer', '--transport', 'i2c', '--node', '0x33').node, 0x33)
        self.refused('0x30/0x31/0x32/0x33', '--case', 'steady', '--transport', 'i2c', '--node', '0x28')
        self.refused('SPI slot 0', '--case', 'steady', '--transport', 'spi', '--node', '0x30')
        self.assertEqual(self.parse('--case', 'steady', '--transport', 'i2c', '--i2c-hz', '100000').i2c_hz, 100_000)

    def test_peer_absent_address_and_skippable_malformed_part(self):
        # The absent address is the next strap address: 0x31 for 0x30, back to 0x30 for 0x33; the S3's other one.
        for node, absent in ((0x30, 0x31), (0x32, 0x33), (0x33, 0x30)):
            self.assertEqual(bench.absent_node(SimpleNamespace(aux_kind='f411', node=node)), absent)
        for node, absent in ((0x28, 0x29), (0x29, 0x28)):
            self.assertEqual(bench.absent_node(SimpleNamespace(node=node)), absent)
        args = self.parse('--case', 'peer', '--transport', 'i2c', '--node', '0x32', '--skip-malformed')
        self.assertTrue(args.skip_malformed)
        self.assertIn('72:1:node_id=51', configure(SimpleNamespace(
            transport='i2c', case='peer', node=0x32, servo_mode='hold_park', aux_kind='f411'))[1][0])
        self.refused('only to --case peer', '--case', 'steady', '--transport', 'i2c', '--skip-malformed')
        # The absent-peer part runs; the malformed part and its waveform are left out.
        runner = bench.Bench(Mock(), args, {})
        state = dict(state=bench.CYCLIC, good_cycles=10, lost_cycles=0)
        counts = iter([dict(aborted=0, reopened=1), dict(aborted=5, reopened=1)])
        with patch.object(runner, 'cycle', side_effect=[state, {**state, 'good_cycles': 99}]), \
                patch.object(runner, 'i2c_counts', side_effect=lambda: next(counts)), \
                patch.object(runner, 'loop_stats', return_value=[0, 0, 0, 0]), \
                patch.object(runner, 'active', side_effect=lambda label, code: label == 'hil_absent'), \
                patch.object(bench, 'checkpoint') as checkpoint, patch.object(bench.time, 'sleep'):
            runner.peer()
        checkpoint.assert_not_called()
        self.assertEqual(runner.report['peer']['malformed'], 'skipped')
        bench.measure_waveform(SimpleNamespace(case='peer', skip_malformed=True), {})  # no wave.json needed

    def test_the_boot_line_names_the_image(self):
        args = self.parse('--case', 'steady', '--transport', 'i2c', '--i2c-hz', '100000')
        line = ('aux boot board=blackpill-f411 transport=i2c node_id=0x30 straps=0x0{clock} session=0x1234 '
                'version=0.9.4 build_id=0badc0de link=ok\r\n')

        def check(text, **changes):
            for key, value in changes.items():
                setattr(args, key, value)
            report = {}
            with patch.object(bench, 'aux_capture', return_value='noise\n' + text) as capture:
                bench.check_f411_boot(args, report)
            capture.assert_called_once_with(args, seconds=4, path=args.out / 'aux-boot.log', dtr=True)
            return report['aux_boot']

        self.assertEqual(check(line.format(clock=' i2c_hz=100000')), dict(
            board='blackpill-f411', transport='i2c', node_id=0x30, straps=0, i2c_hz=100_000, session=0x1234,
            version='0.9.4', build_id='0badc0de', link='ok'))
        for text, changes, message in ((line.format(clock=' i2c_hz=400000'), {}, 'i2c_100khz'),
                                       (line.format(clock='').replace('=i2c', '=spi'), {}, 'flash the F411 I2C'),
                                       (line.format(clock=' i2c_hz=400000'), dict(i2c_hz=400_000, node=0x31),
                                        'check its straps')):
            with self.subTest(text=text), self.assertRaisesRegex(RuntimeError, message):
                check(text, **changes)
        with self.assertRaisesRegex(bench.NoBootLine, 'lacks the aux boot line'):
            check('aux link: cyc_good=1\n')

    def test_i2c_steady_gates_the_target_counters(self):
        clean = dict(requests=10, partial=0, rx_overflow=0, rx_overrun=0, bus_release=0, berr=0, arlo=0, ovr=0,
                     resets=10, start_fallback=0, reply_busy=0, link=2000, stats=2000, hal_open_fail=0)
        report = dict(aux_before=dict(driver=[clean]),
                      aux_stats=dict(driver=[{**clean, 'requests': 99, 'resets': 99, 'reply_busy': 3}]))
        bench.f411_counters_clean(report, 'i2c')
        self.assertEqual(set(report['f411_counters']['after']), set(bench.F411_I2C_CLEAN_COUNTERS))
        for name in bench.F411_I2C_CLEAN_COUNTERS:
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, 'grew across the steady window'):
                bench.f411_counters_clean(dict(aux_before=dict(driver=[clean]),
                                               aux_stats=dict(driver=[{**clean, name: 1}])), 'i2c')

    def test_i2c_prompts_and_reports_name_the_f411_i2c_wiring(self):
        args = self.parse('--case', 'i2c-abort', '--transport', 'i2c')
        report = {}
        with patch.object(bench, 'checkpoint'):
            bench.verify_wiring(args, report)
        for pair in ('PB8 to aux PB10 SCL', 'PB9 to aux PB3 SDA', 'PD10 to aux NRST', '2 kohm pull-ups', 'GND'):
            self.assertIn(pair, report['wiring_confirmed'])
        self.assertNotIn('MOSI', report['wiring_confirmed'])
        runner = bench.Bench(Mock(), args, {})
        runner.instances = {'hil_bus': (bench.I2C, 0)}
        counts = iter([dict(aborted=0, timeouts=0), dict(aborted=2, timeouts=0)])
        with patch.object(runner, 'i2c_counts', side_effect=lambda: next(counts)), \
                patch.object(bench, 'event_stream'), patch.object(bench, 'checkpoint') as checkpoint:
            self.assertEqual(runner.bus_fault('i2c-abort', lambda: 'cyclic')['after'], 'cyclic')
        self.assertIn("hold the F411's NRST button", checkpoint.call_args.args[0])
        self.assertEqual(self.run_report('--case', 'steady', '--transport', 'i2c')['aux_board']['wiring'],
                         dict(PB8='PB10', PB9='PB3', PD10='NRST'))

    def test_the_console_reopens_after_the_aux_resets(self):
        args = self.parse('--case', 'reset', '--transport', 'spi', '--baseline', str(self.out))
        log = self.out.parent / 'aux.log'
        # The CDC port is gone, then back but not yet openable, then captured.
        with patch.object(PortSpec, 'resolve', side_effect=[bench.PortUnavailable('gone'), 'COM13', 'COM13']), \
                patch.object(bench, 'capture', side_effect=[OSError('busy'), 'console text']) as capture, \
                patch.object(bench.time, 'sleep'):
            self.assertEqual(bench.aux_capture(args, seconds=12, path=log), 'console text')
        self.assertEqual(capture.call_args_list, [call('COM13', seconds=12, path=log)] * 2)
        # A drop after the capture has started its log is a failure, not a reopen.
        log.write_bytes(b'aux link: ')
        with patch.object(PortSpec, 'resolve', return_value='COM13'), \
                patch.object(bench, 'capture', side_effect=OSError('dropped')), self.assertRaises(OSError):
            bench.aux_capture(args, seconds=12, path=log)
        # The S3's fixed port is captured as given.
        with patch.object(bench, 'capture', return_value='s3') as capture:
            self.assertEqual(bench.aux_capture(SimpleNamespace(aux_console='COM5'), seconds=1), 's3')
        capture.assert_called_once_with('COM5', seconds=1)

    def test_prompts_and_reports_name_the_f411_wiring_and_motor_pins(self):
        args = self.parse('--case', 'closed-loop', '--transport', 'spi')
        report = {}
        with patch.object(bench, 'checkpoint') as checkpoint:
            bench.verify_wiring(args, report)
            bench.confirm_closed_pins(args, report)
        wiring = report['wiring_confirmed']
        for pair in ('PB12 to aux PB12 NSS', 'PB13 to aux PB13 SCK', 'PB14 to aux PB14 MISO',
                     'PB15 to aux PB15 MOSI', 'PD10 to aux NRST', 'PD0 to aux PA6 PWM', 'PD1 to aux PA5 DIR',
                     'PE7 to aux PB6 encoder A', 'PE8 to aux PB7 encoder B', '10 kohm pull-downs', 'GND'):
            self.assertIn(pair, wiring)
        self.assertNotIn('SDA', wiring)
        self.assertEqual(report['closed_pins_low'], 'PD0 (aux PA6), PD1 (aux PA5), PE7 (aux PB6), PE8 (aux PB7)')
        self.assertIn('PD0 (aux PA6)', checkpoint.call_args.args[0])
        self.assertEqual(self.run_closed_loop_report()['aux_board'], dict(
            kind='f411', board='f411',
            motor_pins=dict(motor_pwm='PA6', motor_dir='PA5', encoder_a='PB6', encoder_b='PB7'),
            wiring=dict(PB12='PB12', PB13='PB13', PB14='PB14', PB15='PB15', PD10='NRST')))

    def test_configure_sends_the_f411_pins_and_timers(self):
        def configured(case):
            args = SimpleNamespace(transport='spi', case=case, node=0, servo_mode='hold_park', aux_kind='f411',
                                   motor_settings=None, stack_bytes=4096)
            return {item.replace(':0:', ':', 1) for item in configure(args)[1][0]}

        steady = configured('steady')
        for setting in ('38:pwm_pin=8', '38:unit=1', '38:ledc_timer=255', '36:pwm_pin=6', '36:dir_pin=5',
                        '36:unit=3', '37:pin_a=22', '37:pin_b=23', '37:unit=4'):
            self.assertIn(setting, steady)
        self.assertIn('38:pwm_pin=28', configured('reject'))  # PB12, the F411's link pin
        closed = configured('closed-loop')
        for setting in ('39:pwm_pin=6', '39:dir_pin=5', '39:pin_a=22', '39:pin_b=23', '39:motor_unit=3',
                        '39:encoder_unit=4'):
            self.assertIn(setting, closed)

    def test_the_spi_watchdog_waveform_needs_no_stale_reply_counter(self):
        directory = self.out.parent / 'wave'
        directory.mkdir()
        args = SimpleNamespace(out=directory, case='link-loss', transport='spi', node=0, servo_mode='hold_park')
        driver = dict(transfers=10, not_armed=0, reply_busy=0, link=2000, stats=2000, hal_open_fail=0)
        report = dict(cut=dict(before=dict(effective_timeout_ms=20)), aux_before=dict(driver=[driver]),
                      aux_stats=dict(driver=[driver]))
        (directory / 'trace.csv').write_text('time_us,pwm\n1,0\n', encoding='utf-8')
        bench.write_json(directory / 'wave.json', dict(
            case='link-loss', transport='spi', node=0, trace='trace.csv', last_valid_to_fallback_us=21_000,
            fallback_us=1500, pwm_off_us=20_500, enable_off_us=20_500, watchdog_flag_lag_exchanges=0))
        bench.measure_waveform(args, report)
        self.assertEqual(report['waveform']['watchdog_flag_lag_exchanges'], 0)

    def test_steady_gates_the_f411_driver_counters(self):
        clean = dict(transfers=10, nss_falls=10, not_armed=1, rx_overrun=0, dma_err=0, spi_err=0, link=2000,
                     stats=2000, hal_open_fail=0)
        report = dict(aux_before=dict(driver=[clean]), aux_stats=dict(driver=[{**clean, 'transfers': 99}]))
        bench.f411_counters_clean(report)
        self.assertEqual(report['f411_counters']['after']['not_armed'], 1)
        for grown in (dict(not_armed=2), dict(rx_overrun=1), dict(dma_err=1), dict(spi_err=3)):
            with self.subTest(grown=grown), self.assertRaisesRegex(RuntimeError, 'grew across the steady window'):
                bench.f411_counters_clean(dict(aux_before=dict(driver=[clean]),
                                               aux_stats=dict(driver=[{**clean, **grown}])))
        s3_line = {key: value for key, value in clean.items() if key not in bench.F411_CLEAN_COUNTERS}
        with self.assertRaisesRegex(RuntimeError, 'lacks not_armed'):
            bench.f411_counters_clean(dict(aux_before=dict(driver=[s3_line]), aux_stats=dict(driver=[s3_line])))
        # steady samples the counters before its window with an F411 aux only.
        runner = bench.Bench(Mock(), SimpleNamespace(transport='spi', case='steady', aux_kind='f411', out=self.out), {})
        with patch.object(bench, 'console_sample', return_value='sample') as sample, \
                patch.object(runner, 'cycle', side_effect=bench.Pending('stop')), self.assertRaises(bench.Pending):
            runner.steady()
        sample.assert_called_once_with(runner.args, self.out / 'aux-before.log')
        self.assertEqual(runner.report['aux_before'], 'sample')

    def test_hello_expects_the_f411(self):
        runner = bench.Bench(Mock(), SimpleNamespace(transport='spi', case='steady', aux_kind='f411'), {})
        for mcu, ok in ((2, True), (1, False)):
            runner.link = lambda mcu=mcu: dict(state=bench.CYCLIC, mcu=mcu, transport=1, program=0)
            with self.subTest(mcu=mcu):
                if ok:
                    self.assertEqual(runner.cycle()['mcu'], 2)
                else:
                    with self.assertRaisesRegex(RuntimeError, 'unexpected aux HELLO'):
                        runner.cycle()


class F411BootloaderTest(F411Inventory):
    """aux_controller 10a: the boot and hold cases (B1-B3)."""

    LINE = ('aux boot board=blackpill-f411 transport=spi node_id=0x00 straps=0x0 session=0x1234 version=0.10.0 '
            'build_id=0badc0de link=started{handoff}\r\n')
    HANDOFF = (' boot_csr=0x{csr:08x} window={window} requested=0 installed=0 sha_us=31000 image_bytes=76848 '
               'bootloader=0.10.0')

    def line(self, csr, window):
        return self.LINE.format(handoff=self.HANDOFF.format(csr=csr, window=window))

    def test_the_cases_run_only_with_the_f411_aux(self):
        for case in ('boot', 'hold'):
            with self.subTest(case=case):
                self.assertEqual(self.parse('--case', case, '--transport', 'spi').case, case)
                with redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
                    bench.parse_args(['--cli', 'cli', '--case', case, '--transport', 'spi', '--out', str(self.out)])
                self.assertIn('only with --main h723 and the F411 aux', errors.getvalue())
        # The S3 aux has no bootloader.
        self.refused('runs only with --aux f411', '--case', 'hold', '--transport', 'spi', '--aux', 's3-aux')

    def test_the_handoff_on_the_boot_line_and_what_each_reset_leaves(self):
        power_up = bench.parse_handoff('noise\n' + self.line(0x0E000000, 0))
        self.assertEqual(power_up, dict(rcc_csr=0x0E000000, window=False, requested=False, installed=False,
                                        sha_us=31000, image_bytes=76848, bootloader='0.10.0'))
        bench.check_handoff('power-up', power_up)
        nrst = bench.parse_handoff(self.line(0x04000000, 1))
        bench.check_handoff('nrst', nrst)
        for event, handoff, message in (
                ('power-up', nrst, 'must start the app at once'),
                ('nrst', power_up, 'must open the window'),
                ('nrst', {**nrst, 'rcc_csr': 0x14000000}, 'must open the window'),  # a software reset beside it
                ('nrst', {**nrst, 'sha_us': 0}, 'no image check'),
                ('nrst', None, 'bootloader=none')):
            with self.subTest(event=event, message=message), self.assertRaisesRegex(RuntimeError, message):
                bench.check_handoff(event, handoff)
        self.assertIsNone(bench.parse_handoff(self.LINE.format(handoff=' bootloader=none')))
        with self.assertRaisesRegex(bench.NoBootLine, 'lacks the bootloader handoff'):
            bench.parse_handoff(self.LINE.format(handoff=''))
        with self.assertRaisesRegex(bench.NoBootLine, 'lacks the aux boot line'):
            bench.parse_handoff('aux link: cyc_good=1\n')

    def test_boot_reads_the_handoff_after_a_power_up_and_an_nrst_pulse(self):
        args = self.parse('--case', 'boot', '--transport', 'spi')
        runner = bench.Bench(Mock(), args, {})
        lines = [self.line(0x0E000000, 0), self.line(0x04000000, 1)]
        with patch.object(bench, 'aux_capture', side_effect=lines) as capture, \
                patch.object(bench, 'checkpoint') as checkpoint, \
                patch.object(runner, 'cycle', return_value=dict(state=bench.CYCLIC)):
            runner.boot()
        self.assertEqual(checkpoint.call_count, 2)
        self.assertIn('Power-cycle', checkpoint.call_args_list[0].args[0])
        self.assertIn('NRST', checkpoint.call_args_list[1].args[0])
        self.assertEqual(capture.call_args_list[1], call(args, seconds=6, path=self.out / 'aux-boot-nrst.log', dtr=True))
        self.assertTrue(runner.report['boot']['nrst']['handoff']['window'])
        # A window after a power-up fails.
        runner = bench.Bench(Mock(), args, {})
        with patch.object(bench, 'aux_capture', return_value=self.line(0x0C000000, 1)), \
                patch.object(bench, 'checkpoint'), self.assertRaisesRegex(RuntimeError, 'at once'):
            runner.boot()

    def test_hold_reports_the_reason_refuses_arm_and_clears(self):
        args = self.parse('--case', 'hold', '--transport', 'i2c', '--i2c-hz', '100000')
        self.assertEqual(bench.flash_image(args), 'i2c_100khz')
        args.f411_lock = Mock()
        stream_open = [False]
        checkpoint_stream = []

        @contextmanager
        def fake_stream(*_a, **_kw):
            stream_open[0] = True
            try:
                yield
            finally:
                stream_open[0] = False

        def cli_call(*cmd, **kw):
            # COM port must not be held by event_stream when CLI opens it (Windows Access Denied).
            self.assertFalse(stream_open[0])
            return dict(detail=bench.BLOCKS_ARM)

        def link_call():
            self.assertFalse(stream_open[0])
            return dict(state=0, program=1)

        def cycle_call():
            self.assertFalse(stream_open[0])
            return dict(state=bench.CYCLIC)

        def fake_wait(predicate, what, timeout=5.0, interval=.05):
            value = predicate()
            if value:
                return value
            raise AssertionError(('timed out waiting for', what))

        cli = Mock(side_effect=cli_call)
        runner = bench.Bench(cli, args, {})
        runner.instances = dict(hil_node=(bench.LINK, 1))
        active = iter([True, False])

        def active_call(label, code):
            self.assertFalse(stream_open[0])
            return next(active)

        record = dict(kind=1, source=bench.LINK, instance=1, code=bench.BOOTLOADER_HOLD, arg0=bench.HOLD_NO_RECORD)
        with patch.object(bench, 'event_stream', side_effect=fake_stream), \
                patch.object(bench, 'checkpoint', side_effect=lambda msg: checkpoint_stream.append((msg, stream_open[0]))) as checkpoint, \
                patch.object(bench, 'wait_until', side_effect=fake_wait), \
                patch.object(bench, 'read_events', return_value=[record]), \
                patch.object(runner, 'link', side_effect=link_call), \
                patch.object(runner, 'active', side_effect=active_call), \
                patch.object(runner, 'cycle', side_effect=cycle_call):
            runner.hold()
        self.assertIn('f411 --dfu --image i2c_100khz --no-record', checkpoint.call_args_list[0].args[0])
        self.assertEqual([is_open for _, is_open in checkpoint_stream], [True, False])
        self.assertEqual(args.f411_lock.mock_calls, [call.release(), call.acquire()] * 2)
        cli.assert_called_once_with('arm', code=5)
        self.assertEqual(runner.report['hold']['records'], [record])
        # Another reason, or none recorded: fails fast before the second flash.
        for events, message in (([{**record, 'arg0': 4}], 'no-record hold reason'), ([], 'lacks the BootloaderHold')):
            runner = bench.Bench(cli, args, {})
            runner.instances = dict(hil_node=(bench.LINK, 1))
            active = iter([True, False])
            with self.subTest(message=message), patch.object(bench, 'event_stream', side_effect=fake_stream), \
                    patch.object(bench, 'checkpoint') as fail_cp, \
                    patch.object(bench, 'wait_until', side_effect=fake_wait), \
                    patch.object(bench, 'read_events', return_value=events), \
                    patch.object(runner, 'link', side_effect=link_call), \
                    patch.object(runner, 'active', side_effect=active_call), \
                    patch.object(runner, 'cycle', side_effect=cycle_call), self.assertRaisesRegex(RuntimeError, message):
                runner.hold()
            self.assertEqual(fail_cp.call_count, 1)


class PairInventory(H723Inventory):
    """The F411 aux with the S3 beside it on the H723's I2C1."""
    WIRED, AUX = 'a', ('--aux', 'f411')

    def bench_with(self, cli, *extra):
        cli.argv = Mock(return_value=['cli'])
        runner = bench.Bench(cli, self.parse(*extra), {})
        runner.loop, runner.instances = 0, dict(hil_node=(bench.LINK, 1))
        return runner

    def run_order(self, runner, prompt):
        """run() asks for the DFU step `prompt` while the H723's aux buses are idle, before the layout, and expects
        no app to answer after it. Returns the fake Bench and check_f411_boot."""
        args = runner.args
        args.device_id, args.out, args.recovery_file = 'abc', Path('out'), Path('recovery.json')
        args.f411_lock = Mock()
        events, report = [], {}
        fake_bench = Mock(loop=1)
        fake_bench.diagnostics.return_value = []
        fake_bench.link.return_value = dict(state=3)

        @contextmanager
        def fake_layout(*_a, **_kw):
            events.append('layout')
            yield {'loops': [{'id': 1, 'realtime': False}]}

        with patch.object(bench, 'main_device', return_value=Mock()), \
                patch.object(bench, 'verify_wiring'), \
                patch.object(bench, 'checkpoint', side_effect=events.append), \
                patch.object(bench, 'check_f411_boot') as boot_check, \
                patch.object(bench, 'saved_layout', side_effect=fake_layout), \
                patch.object(bench, 'Bench', return_value=fake_bench), \
                patch.object(bench, 'console_sample', return_value={}), \
                patch.object(bench, 'measure_waveform'):
            bench.run(args, report)
        self.assertIn(prompt, events[0])
        self.assertEqual(events[1:], ['layout'])
        self.assertEqual(args.f411_lock.mock_calls, [call.release(), call.acquire()])
        fake_bench.cycle.assert_not_called()
        self.assertEqual(report['aux'], fake_bench.link.return_value)
        return fake_bench, boot_check

    def refused(self, message, *extra, main=('--main', 'h723')):
        with self.subTest(extra=extra), redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
            bench.parse_args(['--cli', 'cli', *main, *(self.AUX if main else ()), '--inventory', str(self.inventory),
                              '--out', str(self.out), *extra])
        self.assertIn(message, errors.getvalue())


class PairTest(PairInventory):
    """Two aux on the H723's I2C1: the F411 and the S3 beside it (aux_controller 9d, aux_controller/D-22)."""

    def test_pair_args_and_report(self):
        args = self.parse('--case', 'pair', '--transport', 'i2c')
        self.assertEqual((args.node, args.peer_node, args.peer_spec.role, args.peer_spec.usb_serial),
                         (0x30, 0x28, 's3-aux', '5A7B000002'))
        self.refused('on --transport i2c', '--case', 'pair', '--transport', 'spi')
        self.refused('only with --main h723', '--case', 'pair', '--transport', 'i2c', main=())
        self.refused('--i2c-hz 400000', '--case', 'pair', '--transport', 'i2c', '--i2c-hz', '100000')
        self.refused('needs --aux f411', '--case', 'pair', '--transport', 'i2c', '--aux', 's3-aux')
        text = self.inventory.read_text(encoding='utf-8')
        start = text.index('[harness.a.h723.aux.s3-aux.roles]')
        self.inventory.write_text(text[:start] + text[text.index('# Harness B'):], encoding='utf-8')
        self.refused('needs the S3 aux beside the F411', '--case', 'pair', '--transport', 'i2c')

    def test_pair_wiring_and_report(self):
        args = self.parse('--case', 'pair', '--transport', 'i2c')
        report = {}
        with patch.object(bench, 'checkpoint'):
            bench.verify_wiring(args, report)
        self.assertIn("the S3 aux's GPIO4 SDA and GPIO5 SCL", report['wiring_confirmed'])
        self.assertEqual(self.run_report('--case', 'pair', '--transport', 'i2c')['aux_board']['peer'],
                         dict(node=0x28, console='s3-aux'))

    def test_pair_layout_has_two_nodes_on_one_bus(self):
        args = SimpleNamespace(transport='i2c', case='pair', node=0x30, peer_node=0x28, servo_mode='hold_park',
                               aux_kind='f411', h723_buses=None)
        self.assertEqual(bench.modules('i2c', 'pair'), [
            (bench.I2C, 'hil_bus'), (bench.LINK, 'hil_node'), (bench.SERVO, 'hil_servo'),
            (bench.LINK, 'hil_peer'), (bench.SERVO, 'hil_peer_servo')])
        cli, writes = configure(args)
        settings = writes[0]
        for setting in ('72:0:node_id=48', '72:1:node_id=40', '72:1:bus=16640', '38:0:pwm_pin=8', '38:0:unit=1',
                        '38:1:node=18433', '38:1:pwm_pin=8', '38:1:unit=0', '38:1:ledc_timer=0'):
            self.assertIn(setting, settings)
        self.assertNotIn('72:1:nrst', ' '.join(settings))  # the S3 has no reset line there (aux_controller/D-22)
        groups = {row.args[1]: row.args for row in cli.call_args_list if row.args[0] == 'sub-config'}
        self.assertIn('72:0:256', groups[0])
        self.assertEqual(groups[1][4:], tuple(f'72:1:{item}' for item in range(256, 269)))

    def test_pair_window_on_recorded_samples(self):
        runner = bench.Bench(Mock(), SimpleNamespace(transport='i2c', case='pair', aux_kind='f411'), {})
        runner.rate = 100

        def samples(rows):
            return [dict(state=state, good_cycles=good, lost_cycles=lost, reply_age_us=age, mcu=mcu, transport=2,
                         program=0) for state, good, lost, age, mcu in rows]

        def window(f411, peer, loops=([0, 0, 0, 0], [0, 0, 0, 0])):
            runner.link = Mock(side_effect=samples(f411))
            runner.peer_link = Mock(side_effect=samples(peer))
            with patch.object(runner, 'loop_stats', side_effect=list(loops)), patch.object(bench.time, 'sleep'):
                return runner.pair_window(5)

        c = bench.CYCLIC
        result = window([(c, 0, 0, 900, 2), (c, 3, 0, 1200, 2), (c, 6, 0, 900, 2)],
                        [(c, 0, 0, 4000, 1), (c, 2, 0, 9000, 1), (c, 5, 0, 4100, 1)])
        self.assertEqual(result['reply_age_us'], dict(f411=1200, peer=9000))
        self.assertEqual((result['after']['good_cycles'], result['peer_after']['good_cycles']), (6, 5))
        with self.assertRaisesRegex(RuntimeError, r'lost cycles \(F411, S3\) \(0, 1\)'):
            window([(c, 0, 0, 900, 2), (c, 6, 0, 900, 2)], [(c, 0, 0, 4000, 1), (c, 5, 1, 4000, 1)])
        with self.assertRaisesRegex(RuntimeError, 'non-cyclic'):
            window([(c, 0, 0, 900, 2), (c - 1, 2, 0, 900, 2), (c, 6, 0, 900, 2)],
                   [(c, 0, 0, 4000, 1), (c, 2, 0, 4000, 1), (c, 5, 0, 4000, 1)])
        with self.assertRaisesRegex(RuntimeError, 'overrun'):
            window([(c, 0, 0, 900, 2), (c, 6, 0, 900, 2)], [(c, 0, 0, 4000, 1), (c, 5, 0, 4000, 1)],
                   loops=([0, 0, 0, 0], [0, 1, 0, 0]))

    def test_pair_budget(self):
        # 36 ms at 100 Hz: three periods and the 5 ms margin leave at most 1 ms of packed estimate.
        self.assertEqual(bench.packed_estimate_max_us(dict(effective_timeout_ms=36), 100), 1000)
        directory = self.out.parent / 'wave'
        directory.mkdir()
        (directory / 'trace.csv').write_text('t\n', encoding='utf-8')
        args = SimpleNamespace(out=directory, case='pair', transport='i2c', node=0x30, main='h723', i2c_hz=400_000)
        for f411, peer, ok in ((1800, 2900, True), (2500, 2600, False)):
            with self.subTest(f411=f411, peer=peer):
                bench.write_json(directory / 'wave.json', dict(case='pair', transport='i2c', node=0x30,
                                                               trace='trace.csv', f411_exchange_us=f411,
                                                               peer_exchange_us=peer))
                report = {}
                if ok:
                    bench.measure_waveform(args, report)
                    self.assertEqual(report['pair']['measured_exchange_us']['sum'], 4700)
                else:
                    with self.assertRaisesRegex(RuntimeError, 'half the loop period'):
                        bench.measure_waveform(args, report)

    def test_pair_counters_on_both_consoles(self):
        f411 = dict(partial=0, rx_overflow=0, rx_overrun=0, bus_release=0, berr=0, arlo=0, ovr=0, start_fallback=0,
                    requests=5, link=2000, stats=2000, hal_open_fail=0)
        s3 = dict(exchanges=5, start_fallback=0, timeout_reloads=0, busy_timeouts=0, leftover=0, tx_empty=0,
                  rx_overflow=0, link=2000, stats=2000, hal_open_fail=0)
        report = dict(aux_before=dict(driver=[f411]), aux_stats=dict(driver=[{**f411, 'requests': 9}]),
                      peer_before=dict(driver=[s3]), peer_stats=dict(driver=[{**s3, 'exchanges': 9}]))
        bench.pair_counters_clean(report)
        self.assertEqual(report['peer_counters']['after']['start_fallback'], 0)
        report['peer_stats'] = dict(driver=[{**s3, 'start_fallback': 1}])
        with self.assertRaisesRegex(RuntimeError, 'S3 driver counters grew'):
            bench.pair_counters_clean(report)

    def run_pair(self, peer_loses=False, partial_after=lambda tap: 2):
        """Bench.pair with every bench step stubbed: the prompts it gave and the report it kept."""
        args = SimpleNamespace(transport='i2c', case='pair', aux_kind='f411', out=self.out)
        runner = bench.Bench(Mock(), args, {})
        runner.rate = 100
        calls = dict(f411=0, peer=0)

        def cycle(peer=False):
            name = 'peer' if peer else 'f411'
            calls[name] += 1
            lost = 1 if peer and peer_loses and calls['peer'] == 2 else 0
            return dict(state=bench.CYCLIC, good_cycles=calls[name] * 100, lost_cycles=lost)

        clean = dict(partial=0, rx_overflow=0, rx_overrun=0, bus_release=0, berr=0, arlo=0, ovr=0,
                     start_fallback=0, link=2000, stats=2000, hal_open_fail=0)
        s3 = dict(start_fallback=0, timeout_reloads=0, busy_timeouts=0, leftover=0, tx_empty=0, rx_overflow=0,
                  link=2000, stats=2000, hal_open_fail=0)

        def console(_args, path):
            tap = path.stem.removeprefix('aux-partial-')
            grown = partial_after(int(tap)) if tap.isdigit() else 0
            return dict(driver=[{**clean, 'partial': grown}])

        state = dict(effective_timeout_ms=36)
        window = dict(after=state, peer_after=state, reply_age_us=dict(f411=900, peer=4000))
        with patch.object(runner, 'cycle', side_effect=cycle), \
                patch.object(runner, 'pair_window', return_value=window), \
                patch.object(runner, 'count', return_value=0), patch.object(runner, 'active', return_value=False), \
                patch.object(runner, 'malformed', return_value=dict(hil_node=3, hil_peer=1)), \
                patch.object(runner, 'bus_fault', return_value={}) as fault, \
                patch.object(bench, 'console_sample', side_effect=console), \
                patch.object(bench, 'peer_sample', return_value=dict(driver=[s3])), \
                patch.object(bench, 'checkpoint') as checkpoint:
            try:
                runner.pair()
            finally:
                self.prompts = [row.args[0] for row in checkpoint.call_args_list]
        self.assertEqual([row.args[0] for row in fault.call_args_list], ['sda-held', 'scl-held'])
        return runner.report

    def test_pair_runs_its_sub_checks_in_order(self):
        report = self.run_pair()
        self.assertEqual(report['pair']['budget']['peer'], dict(effective_timeout_ms=36, packed_estimate_max_us=1000))
        self.assertEqual(len(self.prompts), 3)
        for prompt, words in zip(self.prompts, ("F411's NRST", "S3 aux's EN", 'Tap SDA to GND'), strict=True):
            self.assertIn(words, prompt)
        self.assertEqual(report['pair']['partial']['malformed_after'], dict(hil_node=3, hil_peer=1))
        self.assertEqual(report['pair']['partial']['partial_grown'], [2])
        # A tap round that misses the F411's reads is repeated; a second that hits passes.
        report = self.run_pair(partial_after=lambda tap: 0 if tap == 1 else 1)
        self.assertEqual(report['pair']['partial']['partial_grown'], [0, 1])
        self.assertIn('has not grown yet', self.prompts[3])
        # Every round missing leaves the run pending, its evidence kept.
        with self.assertRaisesRegex(bench.Pending, 'did not grow in 3 rounds'):
            self.run_pair(partial_after=lambda tap: 0)
        self.assertEqual(len(self.prompts), 2 + bench.PAIR_TAP_ROUNDS)
        with self.assertRaisesRegex(RuntimeError, 'S3 node lost cycles'):
            self.run_pair(peer_loses=True)


def configure(args):
    """Bench.configure against a CLI that accepts every module; the CLI mock and its setting writes."""
    writes, instances = [], []

    def command(op, *rest):
        if op == 'add':
            kind, label, loop = rest
            instance = sum(row['type'] == kind for row in instances)
            instances.append(dict(type=kind, instance=instance, label=label, loop=loop, state=0))
            return {'instance': instance}
        if op == 'set':
            writes.append(rest)
        elif op in ('get-pending', 'get'):
            return {'typed_values': [0] * len(rest)}
        elif op == 'instances':
            return instances
        elif op == 'items':
            return [{'name': name, 'id': 256 + i} for i, name in enumerate(
                ('duty', 'waiting_for_command', 'params_pending', 'state_age_us', 'params_ready'))]

    def assignments(_cli, kind, instance, **params):
        return [f'{kind}:{instance}:{name}={value}' for name, value in params.items()]

    cli = Mock(side_effect=command)
    info = HilCli().info
    cli.reboot.return_value = info
    with patch.object(bench, 'assignments', assignments):
        bench.Bench(cli, args, {}).configure(info)
    return cli, writes


class UpdateTest(PairInventory):
    """aux_controller 10b1: the host updates the F411 through the main (B1-B5)."""

    def setUp(self):
        super().setUp()
        self.loop = [100, 0, 20, 30]
        self.link = dict(state=bench.CYCLIC, good_cycles=10, lost_cycles=0, reset_count=1)

    def runner(self, *extra, transport='spi', **replies):
        answers = {'aux-update': dict(size=80_000, elapsed_ms=4_000, state='done'), **replies}
        return self.bench_with(Mock(side_effect=lambda *command, **_kw: answers[command[0]]),
                               '--case', 'update', '--transport', transport, '--image', 'new.bin', *extra)

    @contextmanager
    def patched(self, runner, *, peer_after=None, loop_after=None, active=(False,)):
        peers = iter([self.link, peer_after or {**self.link, 'good_cycles': 20}])
        loops = iter([self.loop, loop_after or self.loop])
        states = iter(active)
        with patch.object(runner, 'cycle', side_effect=lambda peer=False: next(peers) if peer else self.link), \
                patch.object(runner, 'link', return_value={**self.link, 'reset_count': 0}), \
                patch.object(runner, 'loop_stats', side_effect=lambda: next(loops)), \
                patch.object(runner, 'active', side_effect=lambda *_: next(states)), \
                patch.object(bench, 'link_main_stacks', return_value=dict(main=4000)), \
                patch.object(bench, 'checkpoint') as checkpoint:
            yield checkpoint

    def test_update_args(self):
        self.assertEqual(self.parse('--case', 'update', '--transport', 'spi', '--image', 'a.bin').node, 0)
        args = self.parse('--case', 'update', '--transport', 'i2c', '--image', 'a.bin')
        self.assertEqual((args.node, args.peer_node), (0x30, 0x28))
        self.refused('go together', '--case', 'update', '--transport', 'spi')
        self.refused('go together', '--case', 'steady', '--transport', 'spi', '--image', 'a.bin')
        self.refused('apply only to --case update', '--case', 'steady', '--transport', 'spi', '--hung')
        self.refused('--i2c-hz 400000', '--case', 'update', '--transport', 'i2c', '--i2c-hz', '100000', '--image', 'a')
        self.refused('only with --main h723', '--case', 'update', '--transport', 'spi', '--image', 'a', main=())
        self.assertIn((bench.LINK, 'hil_peer'), bench.modules('i2c', 'update'))
        self.assertNotIn((bench.LINK, 'hil_peer'), bench.modules('spi', 'update'))

    def test_a_whole_update_reports_its_rate_and_watches_the_loop_and_the_peer(self):
        runner = self.runner(transport='i2c')
        with self.patched(runner):
            out = runner.whole_update('72:1')
        self.assertEqual((out['bytes_per_s'], out['peer']['good_cycles'], out['resets']), (20_000, 20, 1))
        for label, patches in (('the S3 aux noticed', dict(peer_after={**self.link, 'good_cycles': 20, 'lost_cycles': 1})),
                               ('overrun during the update', dict(loop_after=[200, 1, 20, 30])),
                               ('must clear AuxInBootloader', dict(active=(True,)))):
            with self.subTest(label=label), self.patched(runner, **patches), self.assertRaisesRegex(RuntimeError, label):
                runner.whole_update('72:1')

    def test_a_hung_app_is_only_updated(self):
        runner = self.runner('--hung')
        with self.patched(runner), patch.object(runner, 'link', return_value=dict(state=0, reset_count=0)), \
                patch.object(bench, 'cut_update') as cut:
            runner.update()
        cut.assert_not_called()
        self.assertIn('hung', runner.report['update'])

    def test_hung_run_prompts_before_layout_and_skips_prechecks(self):
        runner = self.runner('--hung', transport='i2c')
        self.assertTrue(bench.f411_i2c(runner.args))
        fake_bench, boot_check = self.run_order(runner, '--image i2c --startup-test hang')
        boot_check.assert_not_called()
        fake_bench.update.assert_called_once()

    def interrupted(self, *, codes=(0, 5), resets=3, ends=(dict(state='done'), dict(state='error', error='link_lost'))):
        """update() with the host cut, an NRST pulse during the erase and one during the transfer."""
        statuses = iter([dict(state='receiving'), *ends])
        details = iter([bench.AUX_UPDATE_ACTIVE, bench.BLOCKS_ARM])
        counts = iter([1, 10, 10 + resets])  # after the cut, then before and after the erase pulse
        runner = self.runner()
        whole = dict(status='done', resets=2)
        runner.cli.side_effect = lambda *command, **_kw: (
            next(statuses) if command[0] == 'aux-update-status' else dict(detail=next(details)))
        processes = [Mock(stderr=['aux entering 0%\n', 'aux erasing 0%\n', 'aux receiving 0%\n', 'aux receiving 12%\n'],
                          returncode=code) for code in codes]
        with patch.object(runner, 'cycle', side_effect=lambda: {**self.link, 'reset_count': next(counts)}), \
                patch.object(runner, 'active', return_value=True), \
                patch.object(runner, 'whole_update', return_value=whole), patch.object(bench, 'checkpoint'), \
                patch.object(bench, 'cut_update') as cut, patch.object(bench, 'resume_update', return_value=whole), \
                patch.object(bench.subprocess, 'Popen', side_effect=processes), patch('builtins.print') as shown:
            runner.update()
        cut.assert_called_once_with(['cli'], 30)
        self.assertEqual([call.args for call in shown.call_args_list], [('PRESS NRST NOW',)] * 2)
        return runner.report['update']

    def test_the_cut_and_both_resets_are_recovered(self):
        result = self.interrupted()
        self.assertEqual(sorted(result), ['cut', 'full', 'reset_erasing', 'reset_receiving'])
        self.assertEqual(result['reset_erasing']['resets'], 3)

    def test_an_nrst_press_that_missed_its_moment_is_pending(self):
        lost = dict(state='error', error='link_lost')
        for label, options in (('no more often than in a full update', dict(resets=2)),
                               ('after the erase', dict(codes=(5,), ends=(lost,))),
                               ('not pressed in time', dict(codes=(0, 0)))):
            with self.subTest(label=label), self.assertRaisesRegex(bench.Pending, label):
                self.interrupted(**options)


class RomRecoveryTest(PairInventory):
    """aux_controller 11: the F411's erased bootloader comes back through its ROM bootloader (B0-B4)."""

    def test_recover_args_need_both_images_and_the_extra_pins(self):
        files = ('--image', 'app.bin', '--boot-image', 'boot.bin')
        args = self.parse('--case', 'recover', '--transport', 'i2c', *files)
        self.assertEqual((args.peer_node, args.h723_pins['aux_boot0'], args.peer_nrst),
                         (0x28, bench.h723_pins.code('PD5'), bench.h723_pins.code('PE15')))
        self.assertIn((bench.LINK, 'hil_peer'), bench.modules('i2c', 'recover'))
        self.assertNotIn((bench.LINK, 'hil_peer'), bench.modules('spi', 'recover'))
        self.refused('--boot-image go together', '--case', 'recover', '--transport', 'spi', '--image', 'app.bin')
        self.refused('--boot-image go together', '--case', 'update', '--transport', 'spi', *files)
        self.refused('--image go together', '--case', 'recover', '--transport', 'spi', '--boot-image', 'boot.bin')
        text = self.inventory.read_text(encoding='utf-8')
        lines = [line for line in text.splitlines(keepends=True) if not line.startswith('aux_nrst = "PE15"')]
        self.inventory.write_text(''.join(lines), encoding='utf-8')
        self.parse('--case', 'recover', '--transport', 'spi', *files)
        self.refused('needs aux_nrst in the roles of s3-aux', '--case', 'recover', '--transport', 'i2c', *files)

    def runner(self, transport):
        return self.bench_with(Mock(), '--case', 'recover', '--transport', transport, '--image', 'app.bin',
                               '--boot-image', 'boot.bin')

    def test_the_bus_gets_boot0_only_for_a_recovery(self):
        self.assertEqual(self.runner('spi').bus_config['boot0'], bench.h723_pins.code('PD5'))
        args = self.parse('--case', 'update', '--transport', 'spi', '--image', 'app.bin')
        self.assertNotIn('boot0', bench.Bench(Mock(), args, {}).bus_config)

    def recover(self, transport, *, peer_state=bench.HELD_IN_RESET, not_held='rom', loops=((9, 0), (9, 0)),
                overloads=(0, 0)):
        runner = self.runner(transport)
        statuses = iter([dict(state='error', error='unreachable'),
                         dict(kind='recovery', state='error', error=not_held),
                         dict(kind='recovery', state='receiving'), dict(state='idle')])
        details = iter([bench.BLOCKS_ARM, bench.BLOCKS_ARM, bench.AUX_UPDATE_ACTIVE, bench.BLOCKS_ARM])
        answers = {'aux-update-status': lambda: next(statuses), 'arm': lambda: dict(detail=next(details))}
        runner.cli.side_effect = lambda *command, **_kw: answers.get(command[0], dict)()
        stats = iter(loops)
        with patch.object(runner, 'link', return_value=dict(state=0)), \
                patch.object(runner, 'count', side_effect=overloads), \
                patch.object(runner, 'peer_link', return_value=dict(state=peer_state)), \
                patch.object(runner, 'cycle', return_value=dict(state=bench.CYCLIC)) as cycle, \
                patch.object(runner, 'loop_stats', side_effect=lambda: next(stats)), \
                patch.object(runner, 'whole_update', return_value='updated'), \
                patch.object(runner, 'recovery_with_button', return_value=dict(size=30_000, elapsed_ms=3_000)) as run, \
                patch.object(bench, 'link_main_stacks', return_value={}), \
                patch.object(bench, 'checkpoint') as checkpoint:
            runner.recover()
        self.assertEqual(run.call_args_list, [call(['cli'], cut_at=20), call(['cli'])])
        self.assertIn(call('aux-update-abort'), runner.cli.call_args_list)
        prompts = ' '.join(item.args[0] for item in checkpoint.call_args_list)
        self.assertNotIn('--erase-bootloader', prompts)  # run() asks for it, before the layout
        self.assertEqual("S3 aux's EN (PE15) low" in prompts, transport == 'i2c')
        self.assertEqual(call(peer=True) in cycle.call_args_list, transport == 'i2c')
        return runner.report['recover']

    def test_the_bootloader_is_erased_before_the_layout(self):
        for transport in ('spi', 'i2c'):
            with self.subTest(transport=transport):
                fake_bench, boot_check = self.run_order(self.runner(transport), f'f411 --dfu --image {transport} --erase-bootloader')
                self.assertEqual(boot_check.called, transport == 'i2c')
                fake_bench.recover.assert_called_once()

    def test_the_whole_case(self):
        for transport in ('spi', 'i2c'):
            with self.subTest(transport=transport):
                result = self.recover(transport)
                self.assertEqual(sorted(result), ['aborted', 'erased', 'full', 'not_held', 'update'])
                self.assertEqual((result['full']['bytes_per_s'], result['update']), (10_000, 'updated'))

    def test_what_fails_the_case(self):
        for message, options in (('must be held in reset', dict(peer_state=bench.CYCLIC)),
                                 ('must end in a ROM error', dict(not_held='chip')),
                                 ('overrun during the recovery', dict(loops=((9, 0), (9, 1)))),
                                 ('BusOverloaded during', dict(overloads=(0, 1)))):
            with self.subTest(message=message), self.assertRaisesRegex(RuntimeError, message):
                self.recover('i2c', **options)

    def button(self, lines, *, cut_at=None, status=None):
        """A recovery whose CLI prints `lines`; it fails when aux-update-status then answers `status`, or raises it."""
        runner = self.runner('spi')
        self.report = runner.report
        runner.cli.side_effect = [status]
        output = '{"error": "x"}\n' if status else '{"data": {"bootloader": {"state": "done"}}}'
        process = Mock(stderr=iter(lines), returncode=5 if status else 0, communicate=Mock(return_value=(output, '')))
        with patch.object(bench, 'checkpoint'), patch('builtins.print') as shown, \
                patch.object(bench.subprocess, 'Popen', return_value=process):
            try:
                return runner.recovery_with_button(['cli'], cut_at=cut_at)
            finally:
                self.assertEqual(shown.call_args_list, [call('RELEASE BOOT0 NOW', flush=True)]
                                 if any('receiving' in line for line in lines) else [])
                process.kill.assert_called_once()

    def test_the_button_is_released_once_the_rom_answers(self):
        lines = ['aux erasing 0%\n', 'aux receiving 0%\n', 'aux receiving 21%\n', 'aux done 100%\n']
        self.assertEqual(self.button(lines), dict(state='done'))
        self.assertIsNone(self.button(lines, cut_at=20))
        self.assertNotIn('recovery_failure', self.report)

    def test_a_failed_recovery_keeps_its_evidence(self):
        entering, erasing, receiving = 'aux entering 0%\n', 'aux erasing 0%\n', 'aux receiving 0%\n'
        no_answer, answered = "didn't answer.*no data wires", 'answered, then'
        for lines, cut_at, code, detail, error, message in (
                ([entering, 'no answer\n'], 20, 'rom', 1, bench.Pending, no_answer + '.*no answer'),
                ([entering], None, 'none', 0, bench.Pending, no_answer),
                ([entering], 20, 'rom', 2, RuntimeError, answered),
                ([entering], 20, 'chip', 0x431, RuntimeError, answered),
                ([entering, erasing], 20, 'rom', 1, RuntimeError, answered),
                ([erasing, receiving], 20, 'flash', 256, RuntimeError, answered),
                ([erasing, receiving], None, 'flash', 256, RuntimeError, answered),
                ([erasing, receiving], None, 'start_failed', 0, bench.Pending, 'still held')):
            status = dict(kind='recovery', state='error', error=code, error_detail=detail)
            with self.subTest(lines=lines, cut_at=cut_at, error=code):
                with self.assertRaisesRegex(RuntimeError, message) as raised:
                    self.button(lines, cut_at=cut_at, status=status)
                self.assertIs(type(raised.exception), error)
                self.assertIn(code, str(raised.exception))
                self.assertEqual(self.report['recovery_failure'],
                                 dict(progress=[line.strip() for line in lines], output='{"error": "x"}',
                                      status=status))

    def test_the_evidence_stays_when_the_status_fails_too(self):
        with self.assertRaisesRegex(RuntimeError, 'link lost'):
            self.button(['aux entering 0%\n'], status=RuntimeError('link lost'))
        self.assertEqual(self.report['recovery_failure'], dict(progress=['aux entering 0%'], output='{"error": "x"}'))


class LockTest(F411Inventory):
    """A run and --restore hold the locks of the boards they use (#511, hw_tests/D-54)."""

    H723_F411 = {'bench-h723.lock', 'bench-aux-peer.lock', 'bench-f411.lock'}

    def setUp(self):
        super().setUp()
        self.locks = self.inventory.parent
        self.enterContext(patch.dict('os.environ', private_locks(self.locks)))
        self.enterContext(patch.object(PortSpec, 'resolve', return_value='COM7'))
        self.enterContext(redirect_stdout(StringIO()))
        self.h723 = ('--main', 'h723', *self.AUX, '--inventory', str(self.inventory))

    def run_main(self, *extra, verdict=2):
        """main() up to its first device step; the locks held there and the report."""
        held = []

        def device_step(*_args):
            held.append(held_locks(self.locks))
            raise bench.Pending('stop')

        out = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'run'
        with patch.object(bench, 'run', side_effect=device_step):
            self.assertEqual(bench.main(['--cli', 'cli', '--out', str(out), *extra]), verdict)
        self.assertEqual(held_locks(self.locks), set())
        return held, bench.read_json(out / 'report.json')

    def restore(self, *extra):
        record, held = self.locks / 'layout.json', []
        record.write_text(json.dumps(BenchCli().preflight(None)[1].to_json()), encoding='utf-8')
        with patch.object(bench, 'restore', side_effect=lambda *_a, **_kw: held.append(held_locks(self.locks))):
            bench.main(['--cli', 'cli', *extra, '--restore', str(record)])
        self.assertFalse(record.exists())
        self.assertEqual(held_locks(self.locks), set())
        return held

    def test_a_run_holds_the_selected_boards(self):
        steady = ('--case', 'steady', '--transport', 'spi')
        s3 = {'bench.lock', 'bench-aux-peer.lock'}
        wired = self.inventory.read_text(encoding='utf-8')
        for expected, extra in ((self.H723_F411, (*self.h723, *steady)), ({'bench-h723.lock'}, (*self.h723, '--case', 'bare')),
                                (s3, steady), ({'bench.lock'}, ('--case', 'bare')),
                                ({'bench-aux-peer.lock'}, ('--case', 'agent', '--transport', 'spi'))):
            self.inventory.write_text(bench_text(text=wired) if 'bare' in extra else wired, encoding='utf-8')
            with self.subTest(extra=extra):
                self.assertEqual(self.run_main(*extra)[0], [expected])

    def test_a_restore_holds_the_selected_boards(self):
        self.assertEqual(self.restore(*self.h723), [self.H723_F411])
        self.assertEqual(self.restore('--main', 'h723', '--inventory', str(self.inventory)), [self.H723_F411])  # as printed
        self.assertEqual(self.restore(), [{'bench.lock', 'bench-aux-peer.lock'}])

    def test_only_the_selected_mains_pending_recovery_refuses(self):
        steady = ('--case', 'steady', '--transport', 'spi')
        for record, refused, free in (('bench-h723-recovery.json', self.h723, ()), ('bench-recovery.json', (), self.h723)):
            path = self.locks / record
            path.write_text('{}', encoding='utf-8')
            with self.subTest(record=record):
                held, report = self.run_main(*refused, *steady, verdict=1)
                self.assertEqual(held, [])
                self.assertIn(record, report['detail'])
                with self.assertRaisesRegex(RuntimeError, 'unresolved bench recovery'):
                    self.restore(*refused)
                self.assertEqual(len(self.run_main(*free, *steady)[0]), 1)
                self.assertEqual(len(self.restore(*free)), 1)
            path.unlink()

    def test_a_flash_prompt_frees_only_the_f411(self):
        args, held = self.parse('--case', 'hold', '--transport', 'spi'), []
        with bench.bench_locks(args), patch.object(
                bench, 'checkpoint', side_effect=lambda _message: held.append(held_locks(self.locks))):
            bench.flash_checkpoint(args, 'flash')
            held.append(held_locks(self.locks))
        self.assertEqual(held, [self.H723_F411 - {'bench-f411.lock'}, self.H723_F411])
        self.assertEqual(held_locks(self.locks), set())

    def test_an_f411_taken_at_the_prompt_fails_the_run_and_restores_the_layout(self):
        args, cli, audit = self.parse('--case', 'hold', '--transport', 'spi'), HilCli(), {}
        other = BenchLock(board_lock_path('f411'), command='bench_fw.py f411')
        self.addCleanup(other.release)
        with patch.object(bench, 'checkpoint', side_effect=lambda _message: other.acquire()), \
                self.assertRaisesRegex(BenchLockError, 'bench_fw.py f411'), bench.bench_locks(args), \
                bench.saved_layout(cli, self.locks / 'layout.json', audit, [(bench.LINK, 'hil_node')], 'test-board'):
            cli.pending.append(dict(type=bench.LINK, instance=0, loop=0, label='hil_node', state=0))
            cli.reboot()
            bench.flash_checkpoint(args, 'flash')
        self.assertTrue(audit['restored'])
        self.assertEqual(cli.running, cli.original)
        self.assertEqual(held_locks(self.locks), {'bench-f411.lock'})  # the other process's

    def test_a_leftover_record_of_the_h723_prints_how_to_restore_it(self):
        path = self.locks / 'layout.json'
        path.write_text('retain me', encoding='utf-8')
        args = self.parse('--case', 'steady', '--transport', 'spi')
        device = bench.main_device(args)
        self.assertIsInstance(device, CdcDevice)
        with self.assertRaisesRegex(RuntimeError, 'Recovery record retained') as failure:
            with bench.saved_layout(device, path, {}, [], args.device_id):
                self.fail('must never run the stimulus')
        self.assertIn(str(self.inventory.resolve()), str(failure.exception))
        self.assertNotIn('--endpoint', str(failure.exception))

    def test_the_configured_inventory_is_the_default(self):
        with patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(self.inventory)}):
            args = bench.parse_args(['--cli', 'cli', '--main', 'h723', *self.AUX, '--case', 'steady', '--transport', 'spi',
                                     '--out', str(self.out)])
        self.assertEqual(args.inventory.path, self.inventory)


class RecoveryTest(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        self.enterContext(patch.dict('os.environ', private_locks(directory)))

    def test_drive_sends_values_before_prefix_only_keepalives(self):
        cli = Mock()
        args = SimpleNamespace(transport='spi', case='motor')
        runner = bench.Bench(cli, args, {})
        runner.loop = 0
        runner.drive(['38:0:512'], [.5], 2)
        self.assertEqual(cli.call_args_list, [
            call('cmd-config', 0, 0, '38:0:512'), call('arm'),
            call('cmd-send', 0, 0, .5), call('keepalive', 0, 20, 100),
        ])

    def test_pair_setup_separates_pending_modules_and_live_settings(self):
        args = SimpleNamespace(transport='i2c', case='steady', node=0x28, servo_mode='hold_park')
        cli, writes = configure(args)
        self.assertEqual(len(writes), 2)
        self.assertEqual({item.split(':')[0] for item in writes[0]}, {'65', '72', '38'})
        self.assertEqual(writes[1], ('5:1:1=100', '0:0:4=1000'))
        self.assertEqual(cli.call_args.args[:4], ('sub-config', 0, 1, 5))
        self.assertIn('72:0:256', cli.call_args.args)
        self.assertIn('5:1:258', cli.call_args.args)

    def test_interrupt_restores_saved_layout(self):
        with tempfile.TemporaryDirectory() as directory, redirect_stdout(StringIO()):
            cli = HilCli()
            path = Path(directory) / 'recovery.json'
            audit = {}
            with self.assertRaises(KeyboardInterrupt):
                with bench.saved_layout(cli, path, audit, [(bench.LINK, 'hil_node')], 'test-board'):
                    cli.pending.append(dict(type=bench.LINK, instance=0, loop=0, label='hil_node', state=0))
                    cli('set', '5:0:1=500')
                    cli.reboot()
                    raise KeyboardInterrupt
            self.assertEqual(cli.running, cli.original)
            self.assertEqual(cli.values, cli.original_values)
            self.assertTrue(audit['restored'])
            self.assertFalse(path.exists())

    def test_stack_setting_is_restored_separately_from_live_settings(self):
        class SeparateDomains(HilCli):
            def __call__(self, op, *args):
                if op == 'set' and any(a.startswith('5:0:5=') for a in args):
                    self.assert_single_setting(args)
                return super().__call__(op, *args)

            @staticmethod
            def assert_single_setting(args):
                if len(args) != 1:
                    raise RuntimeError(f'mixed pending and live writes: {args}')

        with tempfile.TemporaryDirectory() as directory:
            cli = SeparateDomains()
            original = {'5:0:5': 4096}
            cli.values.update(original)
            path = Path(directory) / 'recovery.json'
            with bench.saved_layout(cli, path, {}, [], 'test-board', tuple(original), ('5:0:5',)):
                cli('set', '5:0:5=3072')
            self.assertEqual({ref: cli.values[ref] for ref in original}, original)
            self.assertFalse(path.exists())

    def test_offline_cleanup_retains_recovery_and_primary_failure(self):
        with tempfile.TemporaryDirectory() as directory, redirect_stderr(StringIO()) as errors:
            cli = HilCli()
            path = Path(directory) / 'recovery.json'
            audit = {}
            with self.assertRaisesRegex(RuntimeError, 'stimulus failed') as failure:
                with bench.saved_layout(cli, path, audit, [], 'test-board'):
                    cli.offline = True
                    raise RuntimeError('stimulus failed')
            self.assertFalse(audit['restored'])
            self.assertTrue(path.exists())
            self.assertIn('Cleanup also failed', failure.exception.__notes__[0])
            self.assertIn('--restore', errors.getvalue())

    def test_wrong_board_preserves_existing_recovery(self):
        with tempfile.TemporaryDirectory() as directory:
            cli = HilCli()
            path = Path(directory) / 'recovery.json'
            path.write_text('retain me', encoding='utf-8')
            with self.assertRaisesRegex(RuntimeError, 'Recovery record retained'):
                with bench.saved_layout(cli, path, {}, [], 'another-board'):
                    self.fail('must never run the stimulus')
            self.assertEqual(path.read_text(encoding='utf-8'), 'retain me')

    def test_compare_baseline_accepts_device_complete_pending_hello(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            (base / 'ticks.json').write_text('{}', encoding='utf-8')
            (base / 'report.json').write_text(json.dumps({
                'case': 'hello',
                'verdict': 'pending',
                'device_checks_complete': True,
                'transport': 'spi',
                'node': 0,
                'firmware': {'device_id': '13003b000251353036343835', 'build_id': '4f27ca0b687d4dec'},
                'aux': {'build_id': 2831655766},
                'transition': {'max_run_us': 61},
            }), encoding='utf-8')
            args = SimpleNamespace(baseline=base, transport='spi', node=0)
            current = {
                'firmware': {'device_id': '13003b000251353036343835', 'build_id': '4f27ca0b687d4dec'},
                'transition': {'record_tick_us': 47},
            }
            compared = bench.compare_baseline(args, current, {'build_id': 2831655766})
            self.assertEqual(compared['verdict'], 'pending')
            self.assertEqual(compared['worst_setup_tick_us'], 61)
            self.assertEqual(compared['record_minus_worst_setup_us'], -14)


if __name__ == '__main__':
    unittest.main()
