"""Tests for bench.watchdog, on a made-up board and clock."""
import unittest
from unittest.mock import patch

from bench.boards import ADAPTERS
from bench.cli import CliError
from bench.tests.fakes import BenchCli
from bench.watchdog import Uptime, loop_attribution, require_record, wait_record

ELF = 'ab' * 32


class Clock:
    def __init__(self):
        self.now = 1000.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class Board(BenchCli):
    """A board that the watchdog resets `after` seconds into each stall, once for every entry.

    `task` is what the record names; None records the reset without a name.
    """
    endpoint = 'tcp://fake'
    BOOT_S = 0.8
    CALL_S = 0.1

    def __init__(self, clock, *, after=(5.0,), task='core_loop_2', reason=6, kind=2, elf=ELF):
        super().__init__()
        self.clock, self.after = clock, after
        self.record = dict(kind=kind, reset_reason=reason, task=task, elf_sha256=elf)
        self.last = {'kind': 0, 'reset_reason': 3}
        self.boots = [clock.now - 60]  # when each boot starts to answer
        self.stalls = []

    def boot(self):
        return max(at for at in self.boots if at <= self.clock.now)

    def connect(self, timeout=20, probe='info'):
        deadline = self.clock.now + timeout
        while any(at > self.clock.now >= at - self.BOOT_S for at in self.boots):
            if self.clock.now >= deadline:
                raise CliError((probe,), 3, None, '', 'no port')
            self.clock.sleep(0.1)
        return super().connect() if probe == 'info' else self(probe)

    def reboot(self):
        self('save')
        self('reboot')
        self.boots = [self.clock.now + self.BOOT_S]
        self.clock.sleep(self.BOOT_S)
        return self.connect()

    def __call__(self, op, *args):
        self.clock.sleep(self.CALL_S)
        if op == 'diag-info':
            return {'uptime_us': int((self.clock.now - self.boot()) * 1e6)}
        if op == 'crash-record':
            return self.record if len(self.boots) > 1 else self.last
        if op == 'ota-status':
            return {'elf_sha256': ELF}
        if op == 'add':
            self.pending.append(dict(type=args[0], instance=2, loop=255, label=args[1], state=0))
            return {'instance': 2}
        if op == 'bench-stall':
            self.stalls.append(args)
            at = self.clock.now
            for wait in self.after:
                at += wait + self.BOOT_S
                self.boots.append(at)
            return {}
        return super().__call__(op, *args)


class LoopAttributionTest(unittest.TestCase):
    def run_on(self, **options):
        self.clock = Clock()
        self.board = Board(self.clock, **options)
        return loop_attribution(self.board, one_reset_s=8.0, clock=self.clock)

    def assert_restored(self):
        self.assertEqual(self.board.saved, self.board.original)
        self.assertEqual(self.board.running, self.board.original)

    def test_one_reset_that_names_the_loop_passes(self):
        result = self.run_on()
        self.assertEqual(self.board.stalls, [(2, 10_000)])
        self.assertEqual([self.board.values[f'5:2:{item}'] for item in (2, 4)], [True, 1])
        self.assertAlmostEqual(result['reset_to_boot_s'], 5.8, delta=0.3)
        self.assertGreaterEqual(result['steady_s'], 10)
        self.assert_restored()

    def test_it_fails_and_restores_the_layout(self):
        for name, options, message in (
                ('no fault injection', dict(after=()), 'no reset within'),
                ('main instead of the loop', dict(task='h723_main'), "'task': 'core_loop_2'"),
                ('another loop', dict(task='core_loop_1'), "'task': 'core_loop_2'"),
                ('no name', dict(task='', reason=7), "'reset_reason': 6"),
                ('a panic', dict(kind=1), "'kind': 2"),
                ('another image', dict(elf='cd' * 32), 'elf_sha256'),
                ('a second reset before the first look', dict(after=(5.0, 4.0)), 'reset again|more than one reset'),
                ('a second reset later', dict(after=(5.0, 7.0)), 'reset again')):
            with self.subTest(name), self.assertRaisesRegex(AssertionError, message):
                self.run_on(**options)
            self.assert_restored()

    def test_two_resets_before_the_first_reading_are_seen(self):
        clock = Clock()
        board = Board(clock, after=(5.0, 4.0))
        uptime = Uptime(board, clock=clock)
        board('bench-stall', 2, 10_000)
        clock.sleep(11)  # the host looked away
        self.assertGreater(uptime.wait_reset(), ADAPTERS['h723'].one_reset_s)

    def test_without_a_known_time_the_uptime_still_shows_a_second_reset(self):
        clock = Clock()
        self.assertGreater(loop_attribution(Board(clock, after=(9.0,)), clock=clock)['reset_to_boot_s'], 9)
        with self.assertRaisesRegex(AssertionError, 'reset again'):
            loop_attribution(Board(clock, after=(9.0, 4.0)), clock=clock)

    def test_it_refuses_an_armed_board(self):
        clock = Clock()
        board = Board(clock)
        call = board.__class__.__call__
        with patch.object(Board, '__call__', lambda self, op, *args: (
                {'arm_state': 1, 'flags': 0} if op == 'status' else call(self, op, *args))):
            with self.assertRaisesRegex(AssertionError, 'disarmed'):
                loop_attribution(board, clock=clock)
        self.assertEqual(board.stalls, [])

    def test_the_record_is_compared_without_regard_to_case(self):
        require_record(dict(kind=2, reset_reason=6, task='link_rx', elf_sha256=ELF, pc=0), 'link_rx', ELF.upper())
        with self.assertRaisesRegex(AssertionError, 'expected the crash record'):
            require_record({'kind': 0, 'reset_reason': 3}, 'link_rx', ELF)

    def test_wait_record_retries_staging_busy_until_the_reset(self):
        busy = CliError(('crash-record',), 5, {'result': 5, 'detail': 14}, '', 'busy')
        withdrawn = CliError(('crash-record',), 5, {'result': 5, 'detail': 15}, '', 'withdrawn')
        expected = dict(kind=2, reset_reason=6, task='tim5_clock', elf_sha256=ELF)

        class BusyBoard:
            def __init__(self, responses):
                self.responses = list(responses)
                self.calls = 0

            def connect(self, timeout=20, probe='info'):
                self.calls += 1
                item = self.responses.pop(0)
                if isinstance(item, Exception):
                    raise item
                return item

        clock = Clock()
        board = BusyBoard([busy, busy, expected])
        self.assertEqual(wait_record(board, timeout=5.0, clock=clock), expected)
        self.assertEqual(board.calls, 3)

        clock = Clock()
        board = BusyBoard([withdrawn, expected])
        with self.assertRaises(CliError) as raised:
            wait_record(board, timeout=5.0, clock=clock)
        self.assertIs(raised.exception, withdrawn)
        self.assertEqual(board.calls, 1)

        clock = Clock()
        board = BusyBoard([busy] * 10)
        with self.assertRaises(CliError) as raised:
            wait_record(board, timeout=0.5, clock=clock)
        self.assertIs(raised.exception, busy)
        self.assertGreaterEqual(clock.now - 1000.0, 0.5)


if __name__ == '__main__':
    unittest.main()
