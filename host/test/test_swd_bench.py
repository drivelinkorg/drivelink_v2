"""Unit tests for host/test/swd_bench.py on a fake programmer."""

from contextlib import redirect_stderr, redirect_stdout
from functools import partial
import io
import json
from pathlib import Path
import re
import subprocess
import unittest
from unittest.mock import Mock, patch

import swd_bench
from bench import swd, swd_dump
from bench.lock import board_lock_path, recovery_path
from bench.tests.fake_swd import F411_UID, H723_UID, FakeProgrammer, FakeTarget, private_bench
from bench.tests.test_swd_dump import boot_record, memory

ROOT = Path(__file__).resolve().parents[2]


class SwdBenchTest(unittest.TestCase):
    def setUp(self):
        self.root = private_bench(self)
        self.h723 = FakeTarget('h723', H723_UID, memory(boot_record(boot_seq=4, reset_flags=1 << 22)))
        self.f411 = FakeTarget('f411', F411_UID, {swd_bench.F411_SESSION: 7})
        self.programmer = FakeProgrammer(self.h723, self.f411)
        self.enterContext(patch.object(swd_bench, 'open_probe', partial(swd.open_probe, run=self.programmer, sleep=Mock())))
        self.enterContext(patch.object(swd_bench, 'list_probes',
                                       lambda programmer: swd.list_probes(programmer, run=self.programmer)))
        self.enterContext(patch.object(swd_bench, 'resolve_programmer', return_value='cli'))
        self.sleep = self.enterContext(patch.object(swd_bench.time, 'sleep'))

    def run_bench(self, *args):
        out, err, report = io.StringIO(), io.StringIO(), self.root / 'report.json'
        with redirect_stdout(out), redirect_stderr(err):
            code = swd_bench.main(['--inventory', str(ROOT / 'docs/bench.example.toml'), '--out', str(report), *args])
        return code, json.loads(report.read_text(encoding='utf-8')) if report.is_file() else None, err.getvalue()

    def test_probes_names_the_board_behind_each(self):
        code, report, _ = self.run_bench('probes')
        self.assertEqual((code, len(report['probes'])), (0, 2))
        self.assertIn('probe 0', report['boards']['h723'])
        self.assertIn('probe 1', report['boards']['f411'])
        self.programmer.targets = [self.h723]
        self.assertIn('no ST-Link reaches', self.run_bench('probes')[1]['boards']['f411'])

    def test_reads_count_wrong_and_failed_samples_at_each_speed(self):
        self.h723.memory |= {0x08000000 + 4 * index: index for index in range(80)}

        def disturb(arguments):
            if '0x08000000' in arguments and 'freq=4000' in arguments:
                self.programmer.shift = 1

        self.programmer.on_call = disturb
        self.programmer.fail = lambda arguments: 'no answer' if 'freq=1800' in arguments else None
        code, report, _ = self.run_bench('reads', '--board', 'h723', '--khz', '25', '1800', '4000', '--count', '3')
        self.assertEqual(code, 0)
        self.assertEqual([(row['khz'], row['ok'], row['wrong'], row['failed']) for row in report['reads']],
                         [(25, 3, 0, 0), (1800, 0, 0, 3), (4000, 0, 3, 0)])
        self.assertIn('no answer', report['reads'][1]['last_error'])

    def test_flash_counts_the_cycles_and_fails_on_an_error(self):
        image = self.root / 'app.bin'
        image.write_bytes(b'app')
        arguments = ('flash', '--board', 'f411', '--count', '4', '--write', str(image), '0x0800C000')
        code, report, _ = self.run_bench(*arguments, '--khz', '950')
        self.assertEqual((code, report['flash'][0]['ok'], self.f411.resets), (0, 4, 4))
        self.assertTrue(all('freq=950' in call for call in self.programmer.commands('-w')))
        self.programmer.fail = lambda call: 'mismatch' if '-w' in call and 'freq=4000' in call else None
        code, report, _ = self.run_bench(*arguments, '--khz', '950', '4000')
        self.assertEqual((code, [row['failed'] for row in report['flash']]), (1, [0, 4]))

    def test_an_h723_that_waits_for_its_recovery_is_left_alone(self):
        image = self.root / 'app.bin'
        image.write_bytes(b'app')
        recovery_path(board_lock_path('h723'), 'h723').write_text('{"run": "x"}', encoding='utf-8')
        for arguments in (('flash', '--board', 'h723', '--write', str(image), '0x08020000'),
                          ('halt', '--board', 'h723', '--tool', 'programmer')):
            with self.subTest(command=arguments[0]):
                code, _, error = self.run_bench(*arguments)
                self.assertEqual((code, self.programmer.calls), (1, []), error)
                self.assertIn('recover', error)

    def test_a_halt_that_fails_halfway_lets_the_core_run_again(self):
        self.programmer.fail_at = lambda command, _values: 'USB lost' if self.h723.halted and command == '-r32' else None
        code, _, error = self.run_bench('halt', '--board', 'h723', '--tool', 'programmer')
        self.assertEqual((code, self.h723.halted), (1, False), error)
        self.assertIn('USB lost', error)

    def test_halt_tells_a_restart_from_a_board_that_ran_on(self):
        def restart(seconds):
            if seconds == swd_bench.AFTER_S and self.watchdog:
                self.h723.memory |= memory(boot_record(boot_seq=5, reset_flags=1 << 26))

        self.sleep.side_effect = restart
        for self.watchdog, flags in ((False, ['PIN']), (True, ['IWDG1'])):
            with self.subTest(watchdog=self.watchdog):
                code, report, _ = self.run_bench('halt', '--board', 'h723', '--tool', 'programmer')
                self.assertEqual((code, report['restarted'], report['after']['reset_flags']), (0, self.watchdog, flags))
                self.assertEqual((report['held']['halted'], report['held']['halted_at_end']), (True, True))
        held = self.programmer.commands('-halt')
        self.assertEqual(len(held), 2)
        for call in held:  # the halt lasts as long as its session: one call halts, reads for 10 s and runs again
            self.assertEqual(call[-1], '-run')
            self.assertIn(str(4 * round(10 * swd.HOLD_WORDS_PER_S)), call)

    def test_halt_tells_a_reset_inside_the_halt(self):
        for self.h723.reset_in_halt in (False, True):
            with self.subTest(reset=self.h723.reset_in_halt):
                code, report, _ = self.run_bench('halt', '--board', 'h723', '--tool', 'programmer')
                held = report['held']
                self.assertEqual((code, held['halted'], held['halted_at_end'], held['reset_in_halt']),
                                 (0, True, not self.h723.reset_in_halt, self.h723.reset_in_halt))

    def test_openocd_needs_a_single_probe_and_gets_one_session(self):
        done = Mock(return_value=subprocess.CompletedProcess([], 0, '', ''))
        with patch.object(swd_bench, 'openocd_path', return_value='openocd'), \
                patch.object(swd_bench.halt_with_openocd, '__defaults__', (done,)):
            code, _, error = self.run_bench('halt', '--board', 'f411', '--tool', 'openocd')
            self.assertEqual((code, done.called), (1, False))
            self.assertIn('unplug the other one', error)
            self.programmer.targets = [self.f411]
            code, report, error = self.run_bench('halt', '--board', 'f411', '--tool', 'openocd', '--seconds', '3')
        self.assertEqual((code, report['restarted']), (0, False), error)
        argv = done.call_args.args[0]
        self.assertIn('target/stm32f4x.cfg', argv)
        self.assertLess(argv.index('halt'), argv.index('sleep 3000'))
        self.assertLess(argv.index('sleep 3000'), argv.index('resume'))

    def test_the_f411_session_word_is_where_the_bootloader_keeps_it(self):
        text = (ROOT / 'aux_controller/bootloader/include/drivelink/aux_bootloader/shared_block.hpp').read_text(
            encoding='utf-8')
        block = text[text.index('struct SharedBlock {'):]
        fields = re.findall(r'^\s+(?:uint32_t|Handoff) (\w+)', block[:block.index('};')], re.MULTILINE)
        self.assertEqual(fields, ['request', 'request_check', 'handoff', 'session_magic', 'last_session', 'reserved'])
        handoff = int(re.search(r'sizeof\(Handoff\) == (\d+)U', text)[1])
        self.assertEqual(0x2001FFC0 + 4 + 4 + handoff + 4, swd_bench.F411_SESSION)
        self.assertEqual(swd_dump.REGISTERS['f411']['reset_flags'], 0x40023874)


if __name__ == '__main__':
    unittest.main()
