"""The M14 bench script's parsing, inventory checks and b2 flow, against a fake link_probe and CLI."""

from pathlib import Path
import subprocess
import tempfile
import types
import unittest

import h723_uart_bench as bench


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


if __name__ == '__main__':
    unittest.main()
