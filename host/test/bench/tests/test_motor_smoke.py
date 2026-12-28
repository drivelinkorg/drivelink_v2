"""motor_smoke's tracking checks against simulated shafts, on a fake clock."""
import contextlib
import io
import math
import unittest
from unittest.mock import patch

from bench.feed import Disarmed
import motor_smoke

PERIOD = .2  # one command and sample through the CLI


class Clock:
    now = 0.

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class TrackingTest(unittest.TestCase):
    def setUp(self):
        self.clock = Clock()
        self.enterContext(patch('motor_smoke.time', self.clock))
        self.enterContext(patch('bench.wait.time', self.clock))
        self.enterContext(patch('bench.feed.time', self.clock))

    def groups(self, position, waiting=lambda t: False, disarmed=lambda t: False):
        """A command group whose shaft is at `position(t)`, t seconds from now."""
        start = self.clock.now

        def cli(command, *_):
            self.clock.sleep(PERIOD / 2)
            now = self.clock.now - start
            if command == 'status':
                return {'arm_state': 0 if disarmed(now) else 1, 'last_disarm_reason': 2}
            speed = (position(now) - position(now - .001)) / .001
            return {'epoch': 1, 'typed_values': [position(now), speed, .1, 2., waiting(now), .1]}

        return motor_smoke.Groups(cli, [], [], 50, [])

    def track(self, position, **kw):
        with contextlib.redirect_stdout(io.StringIO()):
            motor_smoke.track_velocity(self.groups(position, **kw), [0, 2, 0], 2, .4, waiting_index=4)

    @staticmethod
    def settling(speed, tau):
        return lambda t: speed * (t - tau * (1 - math.exp(-t / tau)))

    def test_accepts_the_target_speed(self):
        for tau in (.05, .6, 1):
            self.track(self.settling(2, tau))

    def test_accepts_late_samples_around_the_target_speed(self):
        # The plant steps late: positions arrive up to 100 ms old.
        self.track(lambda t: 2 * (t - .1 * (math.sin(40 * t) + 1) / 2))

    def test_rejects_a_wrong_settled_speed(self):
        # Each of these averages 2 rad/s for a second while it speeds up.
        for speed, tau in ((2.6, .6), (3, .6), (3, 1), (4, 1)):
            with self.subTest(speed=speed, tau=tau), self.assertRaisesRegex(AssertionError, 'velocity tracking'):
                self.track(self.settling(speed, tau))

    def test_rejects_a_command_that_becomes_stale(self):
        with self.assertRaisesRegex(AssertionError, 'became stale'):
            self.track(lambda t: 2 * t, waiting=lambda t: not 1 < t < 3)

    def test_names_a_disarm_instead_of_a_stale_command(self):
        # Disarmed before the first sample (once a timeout after 20 s), or while tracking.
        for start in (0, 3):
            with self.subTest(start=start), self.assertRaisesRegex(Disarmed, 'command loop: Watchdog'):
                began = self.clock.now
                self.track(lambda t: 2 * t, waiting=lambda t, start=start: t > start,
                           disarmed=lambda t, start=start: t > start)
            self.assertLess(self.clock.now - began, start + 1)

    def position(self, shaft, target=1, tolerance=.15):
        # The real motor's condition in run_motor.
        reached = motor_smoke.sustained(lambda s: abs(s[0] - target) < tolerance, motor_smoke.HOLD_S)
        self.groups(shaft).drive_until([0, 0, target], None, reached, 'position')

    def test_position_must_stay_at_the_target(self):
        self.position(lambda t: 1 - math.exp(-t))
        with self.assertRaisesRegex(AssertionError, 'position'):
            self.position(lambda t: .5 * t)  # runs on through the target


class StalledDevice:
    """A 50 Hz control loop that a 2 s stall stops, behind the CLI on a fake clock.

    Status is sent at 10 Hz. The monitor disarms `monitor_after` seconds into the
    stall; the loop counts the 99 missed periods when the stall ends. A status
    read without a fixed rate loses `detect` seconds to rate detection. Until the
    stall, only one CLI call may come between two commands: they feed the watchdog.
    """

    def __init__(self, clock, monitor_after=.07, reason=4, detect=0.):
        self.clock, self.monitor_after, self.reason, self.detect = clock, monitor_after, reason, detect
        self.stalled_at, self.rearmed, self.unfed = math.inf, False, None

    def feed(self, command):
        if command == 'cmd-send':
            self.unfed = 0
        elif self.unfed is not None and self.stalled_at == math.inf:
            self.unfed += 1
            assert self.unfed == 1, ('two CLI calls without feeding the watchdog', command)

    def __call__(self, command, *_):
        self.feed(command)
        self.clock.sleep(.1)
        if command == 'bench-stall':
            self.stalled_at = self.clock.now
        self.rearmed |= command == 'arm'
        duty = .2 if self.stalled_at == math.inf else 0.
        return {'epoch': 1, 'typed_values': [1., 2., duty, 2., False, duty]}

    def link_baud(self):
        self('get')
        return 921600

    def frames(self, command, count, *, baud=None):
        self.clock.sleep(.1 + (0 if baud else self.detect))
        frames = []
        for _ in range(count):
            self.clock.sleep(.1)
            into = self.clock.now - self.stalled_at
            fault = into >= self.monitor_after
            frames.append({'arm_state': 2 if fault else 1, 'last_disarm_reason': self.reason if fault else 0,
                           'overruns': [{'loop_id': 0, 'overruns': 99 if into >= 2 else 0}]})
        return frames


class StallTest(unittest.TestCase):
    def check(self, **kw):
        clock = Clock()
        self.enterContext(patch('motor_smoke.time', clock))
        device = StalledDevice(clock, **kw)
        groups = motor_smoke.Groups(device, [], [], 50, [])
        groups.drive_sample([0, 2, 0], None)
        with contextlib.redirect_stdout(io.StringIO()):
            motor_smoke.stall_check(device, groups, [0, 2, 0], 2000, 50)
        return device

    def test_accepts_a_disarm_during_the_stall(self):
        self.assertTrue(self.check().rearmed)

    def test_does_not_depend_on_finding_the_rate(self):
        self.check(detect=2.)

    def test_rejects_a_disarm_after_the_stall(self):
        with self.assertRaisesRegex(AssertionError, 'not provably the monitor'):
            self.check(monitor_after=2.)

    def test_rejects_another_disarm_reason(self):
        with self.assertRaisesRegex(AssertionError, 'not LoopStalled'):
            self.check(reason=2)


class ReceiveTaskTest(unittest.TestCase):
    @staticmethod
    def check(effective, **info):
        rows = [{'name': 'main', 'effective': 0}, {'name': 'link_rx', 'effective': effective}]
        motor_smoke.check_receive_unpinned(lambda command: rows, {'firmware_version': '1.0', 'core_count': 2, **info})

    def test_accepts_an_unpinned_task(self):
        self.check(-1)

    def test_rejects_a_pinned_or_unreported_task(self):
        for core in (0, 1, -2):
            with self.subTest(core=core), self.assertRaisesRegex(AssertionError, 'pinned to a core'):
                self.check(core)

    def test_skips_a_single_core_device_and_vdev(self):
        self.check(0, core_count=1)
        self.check(-2, firmware_version='1.0-vdev')


if __name__ == '__main__':
    unittest.main()
