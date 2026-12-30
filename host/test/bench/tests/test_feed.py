"""The command loops of the servo smoke and the disarm they report, on a fake clock."""
import unittest
from unittest.mock import patch

from bench.feed import CommandFeed, Disarmed
import servo_smoke

CALL_S = .2  # one CLI process


class Clock:
    now = 0.

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class ServoBoard:
    """A servo in hold_park at -0.5 rad behind the CLI. It slews at `speed` and disarms after 1 s without a command.

    `pauses` maps the number of a command to the seconds that its process takes longer,
    and `sample_pauses` the number of a sample.
    """

    def __init__(self, clock, pauses=(), sample_pauses=(), speed=.6, stuck_at=1.):
        self.sample_pauses, self.samples, self.armed_at = dict(sample_pauses), 0, None
        self.clock, self.pauses, self.speed, self.stuck_at = clock, dict(pauses), speed, stuck_at
        self.position = self.target = -.5
        self.armed, self.fed, self.stepped, self.commands = True, clock.now, clock.now, 0

    def step(self):
        """Move to the present, over a watchdog expiry on the way."""
        expiry = self.fed + 1
        if self.armed and self.clock.now > expiry:
            self.armed, self.position, self.target = False, -.5, -.5
        elif self.armed and self.target > self.position:
            travel = self.speed * (self.clock.now - self.stepped)
            self.position = min(self.position + travel, self.target, self.stuck_at)
        self.stepped = self.clock.now

    def __call__(self, command, *args):
        if command == 'cmd-send':
            self.clock.sleep(self.pauses.get(self.commands, 0))
            self.commands += 1
        if command == 'sub-stream':
            self.clock.sleep(self.sample_pauses.get(self.samples, 0))
            self.samples += 1
        self.clock.sleep(CALL_S)
        self.step()
        if command == 'arm':
            self.armed, self.fed, self.armed_at = True, self.clock.now, self.clock.now
        if command == 'cmd-send' and self.armed:
            self.fed = self.clock.now
            if len(args) > 2:
                self.target = args[2]
        if command == 'status':
            return {'arm_state': int(self.armed), 'last_disarm_reason': 0 if self.armed else 2}
        return {'typed_values': [self.target, self.position, 1500., True, False, 60, 0]}


class LoopTest(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        for module in ('bench.feed.time', 'servo_smoke.time'):
            self.enterContext(patch(module, self.clock))

    def io(self, **kw):
        return servo_smoke.ServoIO(ServoBoard(self.clock, **kw), 0, 1000, [])

    def test_a_slew_without_a_pause_passes(self):
        positions = self.io().slew(.5, 'slew', .45)
        self.assertAlmostEqual(positions[-1], .5)

    def test_a_pause_in_a_slew_is_named(self):
        # Issue 493: the servo went back to its park position, and the case reported "did not converge".
        with self.assertRaisesRegex(Disarmed, r'command loop: Watchdog.*without a command 2\.\d\d s'):
            self.io(pauses={3: 1.8}).slew(.5, 'slew', .45)
        self.assertLess(self.clock.now, 5)

    def test_a_pause_in_a_sample_is_measured(self):
        with self.assertRaisesRegex(Disarmed, r'without a command 2\.\d\d s'):
            self.io(sample_pauses={3: 1.8}).slew(.5, 'slew', .45)

    def test_the_time_before_arm_does_not_count(self):
        io = self.io(speed=9.)
        io.command()
        self.clock.sleep(10)
        io.cli('arm')
        io.slew(.5, 'slew', 1.)
        self.assertLess(io.feed.longest, .5)

    def test_a_second_loop_in_the_same_arm_keeps_an_earlier_gap(self):
        io = self.io()
        io.cli('arm')
        with io.feed.loop():
            io.command([.5])
            self.clock.sleep(1.5)
            io.command([.5])
        with self.assertRaisesRegex(Disarmed, r'command loop: Watchdog.*without a command 1\.\d\d s'):
            with io.feed.loop():
                io.command([.5])
                io.feed.require_armed()
        io.cli('arm')
        with io.feed.loop():
            io.command([.5])
        self.assertLess(io.feed.longest, .5)

    def test_a_failure_before_the_watchdog_time_keeps_its_error(self):
        # The board disarms only while the failure is looked into.
        def slow_status(command, *_):
            clock.sleep(1.8)
            return {'arm_state': 0, 'last_disarm_reason': 2}

        clock, feed = self.clock, CommandFeed(slow_status)
        feed.sent()
        with self.assertRaisesRegex(AssertionError, 'wrong duty') as caught, feed.loop():
            raise AssertionError('wrong duty')
        self.assertNotIsInstance(caught.exception, Disarmed)
        self.assertIn('Watchdog', caught.exception.__notes__[0])

    def test_a_disarm_keeps_the_first_error_in_its_text(self):
        io = self.io()
        with self.assertRaisesRegex(Disarmed, 'no subscription sample received'), io.feed.loop():
            io.command([.5])
            self.clock.sleep(5)
            raise AssertionError('no subscription sample received')

    def test_the_status_of_a_serial_board_is_read_with_a_short_timeout(self):
        calls = []

        def cli(*command):
            calls.append(command)
            return {'arm_state': 1}

        cli.endpoint = 'serial://COM3'
        CommandFeed(cli).require_armed()
        self.assertEqual(calls, [('--timeout-ms', 300, 'status')])

    def test_a_slew_that_stops_short_is_no_disarm(self):
        with self.assertRaisesRegex(AssertionError, 'slew did not converge') as caught:
            self.io(stuck_at=.2).slew(.5, 'slew', .45)
        self.assertNotIsInstance(caught.exception, Disarmed)

    def test_a_pause_while_waiting_for_a_sample_is_named(self):
        with self.assertRaisesRegex(Disarmed, 'command loop: Watchdog'):
            self.io(pauses={1: 1.8}).wait_sample(lambda frame: abs(frame['typed_values'][1] - .5) < 1e-3,
                                                 command_values=[.5])

    def test_a_wait_without_commands_may_find_the_board_disarmed(self):
        io = self.io()
        self.clock.sleep(2)
        with self.assertRaisesRegex(AssertionError, 'servo signal condition not reached') as caught:
            io.wait_sample(lambda frame: False)
        self.assertNotIsInstance(caught.exception, Disarmed)

    def test_an_unreadable_status_keeps_the_failure(self):
        def cli(*_):
            raise AssertionError('CLI timed out')

        with self.assertRaisesRegex(AssertionError, 'the original') as caught, CommandFeed(cli).loop():
            raise AssertionError('the original')
        self.assertIn('CLI timed out', caught.exception.__notes__[0])


if __name__ == '__main__':
    unittest.main()
