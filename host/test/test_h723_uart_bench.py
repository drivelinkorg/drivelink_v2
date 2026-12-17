"""The M14 bench script's parsing, inventory checks and b2 flow, against a fake link_probe and CLI."""

from pathlib import Path
import subprocess
import tempfile
import types
import unittest

import h723_uart_bench as bench
import ota_fixture
import ota_smoke
from bench.lock import OWNER_ENV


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
            answers = endpoint.endswith('USB') == (self.transport == 'usb_cdc')
            if command == 'state':
                out = probe_text('921600 56 57', self.transport) if answers else 'ERROR\t1\t0\t0\tno answer\n'
            elif command == 'watch':
                out = probe_text('921600 56 57', 'uart', 1, ('Unconfirmed', 'Unconfirmed', 'NotReachable'))
            elif command == 'trial':
                self.transport = 'uart'
                out = probe_text('921600 56 57', 'uart', 0, ('Confirmed',))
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
