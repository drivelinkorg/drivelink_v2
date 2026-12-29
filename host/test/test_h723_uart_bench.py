"""The M14 bench script's parsing, inventory checks and b2 flow, against a fake link_probe and CLI."""

import contextlib
import json
from pathlib import Path
import subprocess
import tempfile
import types
import unittest
from unittest import mock

import h723_uart_bench as bench
import ota_fixture
import ota_smoke
from bench.lock import OWNER_ENV
from bench.tests.fakes import bench_text, harness_moved, private_locks


INVENTORY = '''
[bench]
name = "desk"
[boards.h723.uart_link]
port = "COM3"
tx = "PD8"
rx = "PD9"
'''


def probe_text(running, transport, trial=0, outcomes=()):
    lines = ['BAUD\t921600', 'DEVICE\t0123', f'RUNNING\t{running}', f'NEXT\t{running}',
             f'RUNNING_TRANSPORT\t{transport}', f'NEXT_TRANSPORT\t{transport}', f'TRIAL\t{trial}']
    lines += [f'OUTCOME\t{outcome}' for outcome in outcomes]
    return '\n'.join(lines) + '\n'


class FakeTools:
    """The H723 behind link_probe and drivelink-cli: one USB endpoint, one UART endpoint."""

    def __init__(self):
        self.transport, self.calls = 'usb_cdc', []

    def __call__(self, argv, **_):
        self.calls.append(argv)
        out = ''
        if 'link_probe' in argv[0]:
            endpoint, command = argv[1], argv[-4] if argv[-4] in ('trial', 'watch', 'start') else argv[-1]
            answers = (not endpoint.endswith('COM3')) == (self.transport == 'usb_cdc')
            if command == 'state':
                out = probe_text('921600 56 57', self.transport) if answers else 'ERROR\t1\t0\t0\tno answer\n'
            elif command == 'watch':
                out = probe_text('921600 56 57', 'uart', 1, ('Unconfirmed', 'Unconfirmed', 'NotReachable'))
            elif command == 'trial':
                self.transport = argv[argv.index('--transport') + 1] if '--transport' in argv else self.transport
                out = probe_text('921600 56 57', self.transport, 0, ('Confirmed',))
        elif argv[-1] == 'diag-entries':
            out = '{"ok":true,"data":[{"source":4,"instance":0,"code":10,"state":0,"count":1}]}\n'
        elif argv[-1] == 'events':
            out = '{"ok":true,"data":[]}\n'
        return subprocess.CompletedProcess(argv, 0 if 'ERROR' not in out else 1, out, '')


class H723UartBenchTest(unittest.TestCase):
    def test_parse_probe_keeps_the_last_value_and_every_outcome(self):
        values, outcomes = bench.parse_probe(probe_text('115200 56 57', 'uart', 0, ('Unconfirmed', 'Confirmed')))
        self.assertEqual(values['RUNNING'], '115200 56 57')
        self.assertEqual(values['RUNNING_TRANSPORT'], 'uart')
        self.assertEqual(outcomes, ['Unconfirmed', 'Confirmed'])

    def test_steps_run_in_bench_order(self):
        self.assertEqual(bench.select_steps(''), bench.STEPS)
        self.assertEqual(bench.select_steps('b6,b2'), ('b2', 'b6'))
        with self.assertRaises(ValueError):
            bench.select_steps('b9')

    def test_wiring_comes_from_the_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'bench.local.toml'
            path.write_text(INVENTORY, encoding='utf-8')
            table, tx, rx = bench.uart_wiring(path)
            self.assertEqual((table['port'], tx, rx), ('COM3', 56, 57))
            path.write_text(INVENTORY.replace('"PD9"', '"PD10"'), encoding='utf-8')
            with self.assertRaises(ValueError):
                bench.uart_wiring(path)
            path.write_text(INVENTORY + 'hold_main_en = false\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                bench.uart_wiring(path)
            path.write_text('[bench]\nname = "x"\n', encoding='utf-8')
            with self.assertRaises(ValueError):
                bench.uart_wiring(path)

    def test_refused_without_confirm_pins(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'bench.local.toml'
            path.write_text(INVENTORY, encoding='utf-8')
            self.assertEqual(bench.main(['--inventory', str(path)]), 2)
            self.assertEqual(bench.main(['--inventory', str(path), '--steps', 'b9', '--confirm-pins']), 2)

    def test_b2_reverts_then_confirms_on_the_uart(self):
        tools = FakeTools()
        args = types.SimpleNamespace(link_probe='link_probe', cli='drivelink-cli', out='.')
        run = bench.Bench(args, lambda: 'USB', lambda: 'COM3', 56, 57, run=tools, sleep=lambda _: None)
        run.usb = lambda: 'serial://USB'
        run.uart = lambda: 'serial://COM3'
        bench.b2(run)
        self.assertEqual(tools.transport, 'uart')
        self.assertEqual(run.report['steps']['b2']['confirmed'], ['Confirmed'])
        trials = [call for call in tools.calls if 'trial' in call or 'watch' in call]
        self.assertEqual([call[call.index('--transport') + 1] for call in trials], ['uart', 'uart'])
        self.assertEqual([call[call.index('--follow') + 1] for call in trials], ['serial://COM3'] * 2)

    def test_b2_fails_when_the_switch_did_not_revert(self):
        tools = FakeTools()
        tools.transport = 'uart'
        args = types.SimpleNamespace(link_probe='link_probe', cli='drivelink-cli', out='.')
        run = bench.Bench(args, lambda: 'USB', lambda: 'COM3', 56, 57, run=tools, sleep=lambda _: None)
        run.usb = lambda: 'serial://USB'
        with self.assertRaises(bench.Fail):
            bench.b2(run)

    def bench_on(self, transport, usb_port=lambda: 'USB'):
        tools = FakeTools()
        tools.transport = transport
        args = types.SimpleNamespace(link_probe='link_probe', cli='drivelink-cli', out='.')
        run = bench.Bench(args, usb_port, lambda: 'COM3', 56, 57, run=tools, sleep=lambda _: None)
        run.uart = lambda: 'serial://COM3'
        return tools, run

    def test_uart_steps_start_by_switching_to_the_uart(self):
        tools, run = self.bench_on('usb_cdc')
        bench.to_uart(run)
        self.assertEqual(tools.transport, 'uart')
        bench.to_uart(run)  # already there: nothing more
        self.assertEqual(sum('trial' in call for call in tools.calls), 1)

    def test_park_returns_to_usb_following_the_cdc_port_it_last_had(self):
        names = iter(['COM10'])

        def usb_port():
            name = next(names, None)
            if name is None:
                raise bench.PortUnavailable('CDC absent')
            return name

        tools, run = self.bench_on('usb_cdc', usb_port)
        bench.to_uart(run)  # resolves COM10 while USB runs
        tools.calls.clear()
        self.assertTrue(bench.park(run, ask=lambda _: self.fail('no prompt when parked')))
        self.assertEqual(tools.transport, 'usb_cdc')
        trial = next(call for call in tools.calls if 'trial' in call)
        self.assertEqual(trial[trial.index('--follow') + 1], 'serial://COM10')

    def test_park_asks_for_the_jumpers_when_the_h723_stays_on_the_uart(self):
        tools, run = self.bench_on('uart', lambda: (_ for _ in ()).throw(bench.PortUnavailable('CDC absent')))
        prompts = []
        self.assertFalse(bench.park(run, ask=prompts.append))
        self.assertEqual(len(prompts), 1)
        self.assertIn('jumpers', prompts[0])
        self.assertTrue(run.report['jumpers_removed'])
        self.assertIn('park_failure', run.report)

        def no_operator(_):
            raise EOFError
        self.assertFalse(bench.park(run, ask=no_operator))
        self.assertFalse(run.report['jumpers_removed'])

    def test_any_step_error_still_parks_and_writes_the_report(self):
        events = []

        class Fixture:
            _reset_target_id = 0

            def reset_target(self, _target, action):
                events.append(('reset', action.name))
                return types.SimpleNamespace(en_low=True)

        @contextlib.contextmanager
        def lock(path, command):
            yield types.SimpleNamespace(path=Path(path), info=types.SimpleNamespace(token='tok'))

        @contextlib.contextmanager
        def fixture_for_reset(_inventory, _board):
            yield Fixture()
            events.append(('released',))

        def broken(_bench):
            raise RuntimeError('a CLI timeout')

        def restored(run):
            run.record('b8', h723='usb_cdc')

        def parked(_bench, ask=None):
            events.append(('park',))
            return True

        inventory = types.SimpleNamespace(main=types.SimpleNamespace(
            protocol=types.SimpleNamespace(resolve=lambda: 'COM10'), device_id='s3'))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'bench.local.toml'
            path.write_text(INVENTORY, encoding='utf-8')
            # The lock path comes from git; a CI checkout may have no worktree list to read.
            with mock.patch('bench.BenchLock', lock), mock.patch('bench.open_fixture_for_reset', fixture_for_reset), \
                    mock.patch('bench.lock.board_lock_path', lambda kind: Path(directory) / f'{kind}.lock'), \
                    mock.patch.object(bench, 'read_bench', return_value=mock.Mock(inventory=lambda *_a: inventory)), \
                    mock.patch.object(bench, 'refresh'), \
                    mock.patch.object(bench, 'to_uart', lambda _b: events.append(('to_uart',))), \
                    mock.patch.object(bench, 'park', parked), \
                    mock.patch.object(bench, 's3_after_release', lambda *_a: events.append(('s3',)) or 's3'), \
                    mock.patch.dict(bench.RUNS, {'b3': broken, 'b8': restored}):
                verdict = bench.main(['--inventory', str(path), '--confirm-pins', '--steps', 'b3,b8',
                                      '--out', directory])
                report = json.loads((Path(directory) / 'h723-uart-bench.json').read_text(encoding='utf-8'))
                self.assertEqual(verdict, 1)
                self.assertIn('a CLI timeout', report['failure'])
                # EN held, the UART reached, the step failed, the H723 parked, then EN released.
                self.assertEqual(events, [('reset', 'HOLD_RESET'), ('to_uart',), ('park',), ('released',)])

                # A pass: EN is released and the S3 checked before the locks drop.
                events.clear()
                verdict = bench.main(['--inventory', str(path), '--confirm-pins', '--steps', 'b8',
                                      '--out', directory])
                self.assertEqual(verdict, 0)
                self.assertEqual(events, [('reset', 'HOLD_RESET'), ('park',), ('reset', 'RELEASE'), ('s3',),
                                          ('released',)])

    def test_a_run_ends_the_confirmation_of_a_harness_that_was_moved(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.dict('os.environ', private_locks(directory)):
            path = Path(directory) / 'bench.toml'
            path.write_text(bench_text() + INVENTORY[INVENTORY.index('[boards.h723.uart_link]'):], encoding='utf-8')
            with harness_moved(path), mock.patch('bench.BenchLock', side_effect=RuntimeError('stop')), \
                    self.assertRaisesRegex(RuntimeError, 'stop'):
                bench.main(['--inventory', str(path), '--confirm-pins', '--steps', 'b8', '--out', directory])

    def test_the_configured_inventory_is_the_default(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'configured.toml'
            path.touch()
            with mock.patch.dict('os.environ', {'DRIVELINK_BENCH_INVENTORY': str(path)}), \
                    mock.patch.object(bench, 'uart_wiring', side_effect=ValueError('stop')) as wiring:
                self.assertEqual(bench.main(['--confirm-pins', '--steps', 'b8']), 2)
            wiring.assert_called_once_with(path)

    def test_child_lock_env_delegates_h723_lock_to_subprocesses(self):
        lock = types.SimpleNamespace(path=Path('C:/hil/state/bench-h723.lock'),
                                     info=types.SimpleNamespace(token='tok-1234'))
        env = bench.child_lock_env(lock, base_env={'PATH': '/bin'})
        self.assertEqual(env['PATH'], '/bin')
        self.assertEqual(env[OWNER_ENV], 'tok-1234')
        self.assertEqual(env['DRIVELINK_H723_BENCH_LOCK'], str(lock.path))
        seen = {}

        def fake_run(argv, **kwargs):
            seen['env'] = kwargs.get('env')
            return subprocess.CompletedProcess(argv, 0, '{"ok":true,"data":{}}\n', '')

        args = types.SimpleNamespace(link_probe='link_probe', cli='drivelink-cli', out='.')
        run = bench.Bench(args, lambda: 'USB', lambda: 'COM3', 56, 57, run=fake_run, sleep=lambda _: None, env=env)
        run.cli('serial://COM3', 'info')
        self.assertEqual(seen['env'], env)

    def test_ota_smoke_handles_s3_and_h723_descriptors(self):
        with tempfile.TemporaryDirectory() as directory:
            s3_bin = ota_fixture.ota_fixture(11, 's3-cand', 4096, board_id=1, hwcaps_hash=0x12345678)
            s3_path = Path(directory) / 's3.bin'
            s3_path.write_bytes(s3_bin)
            _, s3_hash = ota_smoke.identity(s3_path)
            self.assertEqual(s3_hash, s3_bin[344:376].hex())
            s3_wrong = ota_smoke.wrong_board_prefix(s3_bin)
            self.assertEqual(len(s3_wrong), 512)
            self.assertEqual(s3_wrong[298], s3_bin[298] ^ 0x80)

            h723_bin = bytearray(2048)
            off = 0x2cc
            h723_bin[off:off + 8] = b'DLAPP\0\r\n'
            h723_bin[off + 8] = 2
            h723_bin[off + 9] = 3
            h723_bin[off + 10:off + 12] = (4).to_bytes(2, 'little')
            h723_bin[off + 56:off + 88] = bytes(range(1, 33))
            h723_path = Path(directory) / 'h723.bin'
            h723_path.write_bytes(h723_bin)
            _, h723_hash = ota_smoke.identity(h723_path)
            self.assertEqual(h723_hash, bytes(range(1, 33)).hex())
            h723_wrong = ota_smoke.wrong_board_prefix(bytes(h723_bin))
            self.assertEqual(len(h723_wrong), 1024)
            self.assertEqual(h723_wrong[off + 10], h723_bin[off + 10] ^ 0x80)

            unstamped = bytearray(h723_bin)
            unstamped[off + 56:off + 88] = b'\0' * 32
            with self.assertRaises(AssertionError):
                ota_smoke.descriptor_offset(bytes(unstamped))

    def test_b7_low_stack_raises_fail_with_evidence(self):
        def fake_run(argv, **_):
            if argv[-1] == 'task-stats':
                out = '{"ok":true,"data":[{"name":"main","free_bytes":840},{"name":"link_rx","free_bytes":2776}]}\n'
            else:
                out = '{"ok":true,"data":{"free_bytes":68848}}\n'
            return subprocess.CompletedProcess(argv, 0, out, '')

        args = types.SimpleNamespace(link_probe='link_probe', cli='drivelink-cli', out='.')
        run = bench.Bench(args, lambda: 'USB', lambda: 'COM3', 56, 57, run=fake_run, sleep=lambda _: None)
        with self.assertRaises(bench.Fail) as ctx:
            bench.b7(run)
        self.assertEqual(ctx.exception.args[1]['stacks']['main'], 840)
        self.assertEqual(ctx.exception.args[1]['heap']['free_bytes'], 68848)


if __name__ == '__main__':
    unittest.main()
