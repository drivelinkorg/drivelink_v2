"""Offline fixtures for Phase 7 report handling and layout recovery."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

import aux_hil_bench as bench
from bench import PortSpec
from bench.lock import LOCK_ENV
from bench.tests.fakes import BenchCli
from test_aux_bus_bench import h723_inventory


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
    """`--main h723` against the example inventory with the aux harness declared."""

    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        self.inventory = h723_inventory(directory)
        self.out = Path(directory) / 'run'

    def parse(self, *extra):
        return bench.parse_args(['--cli', 'cli', '--main', 'h723', '--inventory', str(self.inventory),
                                 '--out', str(self.out), *extra])

    def declare_motor_roles(self, **pins):
        """Uncomment the example's [boards.aux.motor_roles], with any pins replaced."""
        text = self.inventory.read_text(encoding='utf-8')
        start = text.index('# [boards.aux.motor_roles]')
        commented = text[start:text.index('\n\n', start)]
        lines = [line[2:].split('#')[0].rstrip() for line in commented.splitlines()]
        lines = [next((f'{role} = "{pin}"' for role, pin in pins.items() if line.startswith(f'{role} ')), line)
                 for line in lines if not any(line.startswith(f'{role} ') and pin is None
                                              for role, pin in pins.items())]
        self.inventory.write_text(text.replace(commented, '\n'.join(lines)), encoding='utf-8')

    def run_closed_loop_report(self):
        """main() up to its first device step, for the report it writes."""
        with patch.object(bench, 'BenchLock'), patch.object(bench, 'require_recovered'), \
                patch.object(bench, 'resource_lock_path'), \
                patch.object(PortSpec, 'resolve', return_value='COM7'), \
                patch.object(bench, 'run', side_effect=bench.Pending('stop')), redirect_stdout(StringIO()):
            self.assertEqual(bench.main(['--cli', 'cli', '--main', 'h723', '--inventory', str(self.inventory),
                                         '--out', str(self.out), '--case', 'closed-loop', '--transport', 'spi']),
                             2)
        return bench.read_json(self.out / 'report.json')


class H723ArgsTest(H723Inventory):

    def refused(self, *extra):
        with self.subTest(extra=extra), redirect_stderr(StringIO()), self.assertRaises(SystemExit), \
                patch.object(PortSpec, 'resolve', return_value='COM7'):
            self.parse(*extra)

    def test_bare_case_takes_the_device_id_from_the_inventory(self):
        args = self.parse('--case', 'bare')
        self.assertEqual(args.device_id.upper(), '0123456789ABCDEF01234567')
        self.assertIsNone(args.aux_console)
        self.assertEqual(args.inventory.harness.aux_roles['aux_nrst'], 0x3A)

    def test_cases_take_buses_and_the_aux_console_from_the_inventory(self):
        with patch.object(PortSpec, 'resolve', return_value='COM7'):
            args = self.parse('--case', 'steady', '--transport', 'i2c', '--i2c-hz', '100000')
            self.assertEqual(args.aux_console, 'COM7')
            self.assertEqual(args.h723_buses['i2c'], dict(unit=1, sda=0x19, scl=0x18, clock_hz=100_000))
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
        self.refused('--case', 'closed-loop', '--transport', 'spi')
        self.refused('--case', 'motor', '--transport', 'spi', '--motor-settings', str(settings))
        self.declare_motor_roles()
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

    def test_motor_roles_are_refused_until_valid(self):
        for pins in (dict(encoder_b=None), dict(motor_pwm='PE10'), dict(motor_dir='PB13'),
                     dict(encoder_a='PD0'), dict(encoder_b='P9')):
            with self.subTest(pins=pins):
                self.inventory = h723_inventory(self.out.parent)
                self.declare_motor_roles(**pins)
                self.refused('--case', 'closed-loop', '--transport', 'spi')

    def test_motion_reports_record_the_motor_roles_and_closed_pins(self):
        self.declare_motor_roles()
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


class F411AuxTest(H723Inventory):
    """The F411 aux on the H723's SPI2 harness (aux_controller 9c, D-12)."""

    def setUp(self):
        super().setUp()
        text = self.inventory.read_text(encoding='utf-8')
        s3_console = 'console = { usb_serial = "5A7B000002", role = "aux-console" }\n# board = "f411"\n'
        self.assertIn(s3_console, text)
        self.inventory.write_text(text.replace(s3_console, 'board = "f411"\n'), encoding='utf-8')

    def test_the_f411_aux_runs_spi_cases_only(self):
        args = self.parse('--case', 'steady', '--transport', 'spi')
        self.assertEqual((args.aux_kind, args.aux_console), ('f411', None))
        self.assertEqual(args.aux_spec.usb_serial, '0123456789ABCDEF89ABCDEF')
        self.assertEqual(args.aux_spec.usb_id, (0x1209, 0x000F))
        self.assertEqual(self.parse('--case', 'bare').aux_kind, 'f411')
        for case in ('steady', 'sda-held', 'i2c-abort'):
            with self.subTest(case=case), redirect_stderr(StringIO()) as errors, self.assertRaises(SystemExit):
                self.parse('--case', case, '--transport', 'i2c')
            self.assertIn('SPI cases only', errors.getvalue())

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
        self.declare_motor_roles()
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


def configure(args):
    """Bench.configure against a CLI that accepts every module; the CLI mock and its setting writes."""
    writes, instances = [], []

    def command(op, *rest):
        if op == 'add':
            kind, label, loop = rest
            instances.append(dict(type=kind, instance=0, label=label, loop=loop, state=0))
            return {'instance': 0}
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


class RecoveryTest(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(tempfile.TemporaryDirectory())
        lock_path = Path(directory).resolve() / 'bench.lock'
        self.enterContext(patch.dict('os.environ', {LOCK_ENV: str(lock_path)}))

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
