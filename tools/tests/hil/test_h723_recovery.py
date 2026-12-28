"""The M9c recovery cases against a simulated WeAct H723, fixture and DFU writer (no hardware)."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import hil  # noqa: F401  (puts host/test on the path)
from bench import boards, h723_recovery as rec
from bench.cli import CliError
from bench.fixture import ResetAction
from bench.tests.fakes import group_state

US = 1_000_000


def led_state(code, ms):
    """`stm32_boot::ledStateAt()`; a blink code is its count, and a tuple is a report of groups."""
    if isinstance(code, tuple):
        return group_state(code, ms)
    if code == 'heartbeat':
        return ms % 1000 < 120
    if code == 'dfu_arming':
        return ms % 100 < 50
    if code == 'install':
        return ms % 500 < 400
    if code == 'rollback':
        return ms % 500 < 100
    if code in ('off', 'dfu', 'boot'):
        return False
    burst = code * 300
    phase = ms % (burst + 1100)
    return phase < burst and phase % 300 < 150


class Image:
    def __init__(self, path, sha):
        self.path, self.elf_sha = Path(path), sha


class FakeBoard:
    """The loader's and app's visible behaviour on a virtual microsecond clock."""

    BOOT_US = 300_000
    HANG_US = 4_000_000  # the loader's software IWDG ends each start of the hang image
    LATE_BOOT_US = 6_300_000  # late-start answers from here on
    LATE_UP_US = 2_700_000  # until the IWDG resets it
    INJECTED_US = 5_000_000  # starve and tim5-stall run this long before their one watchdog reset
    SELFTEST_US = 11 * US
    TASKS = {'starve': 'link_rx', 'tim5-stall': 'tim5_clock'}

    def __init__(self, images, *, install_ms=8000, rollback_ms=6000, slot=0, resume=True, window=True,
                 retry=True, window_us=500_000):
        self.images = images
        self.now = 10 * US
        self.install_us, self.rollback_us = install_ms * 1000, rollback_ms * 1000
        # Broken loaders, for the failure tests: no resume, no window, a pin reset that keeps the
        # failure count, a window of another length.
        self.resume, self.window, self.retry, self.window_us = resume, window, retry, window_us
        self.slot, self.running, self.pending = slot, 'normal', False
        self.flash = 'normal'  # the app in internal flash; None when erased
        self.staged = None
        self.mode, self.since, self.until, self.after = 'app', self.now, None, None
        self.boot_us = self.now - 60 * US
        self.resumed = 0
        self.hold = False  # the loader's hold mark (multi_controller/D-150)
        self.failures = 0
        self.pulses = []
        self.log = []
        self.installs = 0
        self.injected = False  # the marker that lets starve and tim5-stall fail only once
        self.record = None  # this boot's crash record
        self.counter = 118  # the self-test's boot counter
        # Broken startup-test images, for the failure tests.
        self.task, self.resets_on, self.counter_step, self.groups = None, False, 1, None

    # -- clock and modes -------------------------------------------------------------------------

    def enter(self, mode, duration_us=None, after=None):
        self.mode, self.since = mode, self.now
        self.until = None if duration_us is None else self.now + duration_us
        self.after = after
        if mode == 'app':
            self.boot_us = self.now
        self.log.append((self.now, mode))

    def advance(self, us):
        end = self.now + us
        while self.until is not None and self.until <= end:
            self.now = self.until
            after, self.until = self.after, None
            after()
        self.now = end

    def led(self):
        code = {'app': 'heartbeat', 'installing': 'install', 'rolling_back': 'rollback',
                'window': 'dfu_arming'}.get(self.mode, self.mode)
        if self.mode == 'hold':
            code = self.hold_code
        if self.mode == 'app':
            up_us = self.now - self.boot_us
            if self.running in ('fault', 'hang'):
                code = 'off'
            elif self.running == 'late-start':
                code = 9
            elif self.record and self.running in self.TASKS:
                code = 8 if self.record['task'] == self.TASKS[self.running] else 12
            elif self.running == 'selftest' and up_us >= self.SELFTEST_US:
                digits = tuple(int(digit) or 10 for digit in str(self.counter))
                code = self.groups or (11, 1, *digits)
        return 1 if led_state(code, (self.now - self.since) // 1000) else 0

    # -- loader ----------------------------------------------------------------------------------

    def boot_loader(self, *, pin):
        self.hold_was = self.hold
        if pin and self.hold and self.window:
            self.hold = False
            self.enter('window', self.window_us, lambda: self.loader_engine(pin=True))
            return
        self.hold = False
        self.loader_engine(pin=pin)

    def loader_engine(self, *, pin):
        if pin and self.retry:
            self.failures = 0
        self.resumed_next = False
        if self.flash is None:
            return self.enter_hold(2)
        if self.flash in rec.HOLD_FAULTS and self.failures >= 3:
            return self.enter_hold(rec.HOLD_FAULTS[self.flash])
        self.launch()

    def launch(self):
        self.running = self.flash
        if self.running == 'selftest':
            self.counter += self.counter_step
        if self.running == 'late-start':
            self.enter('boot', self.LATE_BOOT_US, self.app_up)
        elif self.running in ('fault', 'hang'):
            self.enter('boot', self.HANG_US if self.running == 'hang' else self.BOOT_US, self.app_failed)
        else:
            self.enter('boot', self.BOOT_US, self.app_up)

    def app_up(self):
        self.resumed = 1 if getattr(self, 'resumed_next', False) else 0
        self.resumed_next = False
        self.enter('app')
        if self.running == 'normal':
            self.injected = False
        if self.running == 'late-start':
            self.until, self.after = self.now + self.LATE_UP_US, self.app_failed
        elif self.running in self.TASKS and (not self.injected or self.resets_on):
            self.injected = True
            self.until, self.after = self.now + self.INJECTED_US, self.watchdog_reset

    def watchdog_reset(self):
        self.record = {'kind': 2, 'reset_reason': 6, 'task': self.task or self.TASKS[self.running],
                       'elf_sha256': self.images[self.running].elf_sha}
        self.enter('boot', self.BOOT_US, self.app_up)

    def app_failed(self):
        self.failures += 1
        if self.failures >= 3:
            return self.enter_hold(rec.HOLD_FAULTS[self.running])
        if self.running == 'late-start':
            return self.launch()
        self.enter('boot', self.HANG_US if self.running == 'hang' else self.BOOT_US, self.app_failed)

    def enter_hold(self, blinks):
        self.hold_code = blinks
        self.hold = True
        self.enter('hold')

    def install(self, image, duration_us, *, resumed=False):
        self.installs += 1
        def done():
            self.flash, self.slot, self.pending = image, 1 - self.slot, True
            self.resumed_next = resumed
            self.launch()
        self.enter('installing', duration_us, done)
        self.install_image = image

    def rollback(self, duration_us, *, resumed=False):
        def done():
            self.flash, self.slot, self.pending = 'normal', 1 - self.slot, False
            self.resumed_next = resumed
            self.launch()
        self.enter('rolling_back', duration_us, done)

    def pin_reset(self):
        self.pulses.append(self.now)
        self.record = None
        mode = self.mode
        if mode == 'installing':
            left = self.until - self.now
            if self.resume:
                self.enter('boot', 100_000, lambda: self.install(self.install_image, left + 50_000, resumed=True))
            else:
                self.enter_hold(10)
        elif mode == 'rolling_back':
            left = self.until - self.now
            self.enter('boot', 100_000, lambda: self.rollback(left + 50_000, resumed=True))
        elif mode == 'window':
            self.enter('dfu')
        elif mode == 'app' and self.pending:
            self.rollback(self.rollback_us)
        elif mode == 'dfu':
            self.boot_loader(pin=True)
        else:
            self.boot_loader(pin=True)


class FakeFixture:
    def __init__(self, board):
        self.board = board

    def led_trace(self, pin, duration_s, *, until=None):
        samples = []
        end = self.board.now + int(duration_s * US)
        while self.board.now < end:
            samples.append((self.board.now, self.board.led()))
            self.board.advance(5000)
            if until is not None and until(samples):
                break
        return samples

    def timed_reset_pulse(self, target):
        before = self.board.now
        self.board.pin_reset()
        self.board.advance(22_000)
        return before, self.board.now

    def reset_target(self, target, action):
        assert action == ResetAction.RELEASE

        class Result:
            lines_state = 0
        return Result()


class FakeDevice:
    def __init__(self, board):
        self.board = board

    def connect(self, timeout=20, probe='info'):
        deadline = self.board.now + int(timeout * US)
        while self.board.mode != 'app' or self.board.running in ('fault', 'hang'):
            if self.board.now >= deadline or self.board.until is None:
                raise CliError(('info',), 3, None, '', 'no CDC')
            self.board.advance(100_000)
        return {'device_id': 'fake'} if probe == 'info' else self(probe)

    def __call__(self, command, *args, timeout=None):
        board = self.board
        if board.mode != 'app':
            raise CliError((command,), 3, None, '', 'no CDC')
        board.advance(50_000)
        if command == 'ota-status':
            return {'state': 1 if board.staged else 0, 'running_slot': board.slot,
                    'boot_slot': board.slot, 'pending_confirm': board.pending,
                    'elf_sha256': board.images[board.running].elf_sha, 'capacity': 917504}
        if command == 'crash-record':
            return board.record or {'kind': 0, 'reset_reason': 3}
        if command == 'diag-info':
            return {'uptime_us': board.now - board.boot_us}
        if command == 'diag-entries':
            return [{'source': 4, 'code': 265, 'count': board.resumed}] if board.resumed else []
        if command == 'ota-abort':
            board.staged = None
            return {}
        if command == 'ota-confirm':
            board.pending = False
            return {'confirmed': True}
        if command == 'ota-upload':
            path = Path(args[0])
            name = 'normal' if path.stem.startswith('normal') else 'variant'
            size = path.stat().st_size
            duration = board.install_us * max(1, size // 1000) // 100
            if '--upload-only' in args:
                board.staged = (name, duration)
                return {'rebooted': False}
            board.install(name, duration)
            self.connect(60)
            return {'rebooted': True, 'confirmed': False}
        if command == 'reboot':
            if board.staged:
                name, duration = board.staged
                board.staged = None
                board.install(name, duration)
            else:
                board.launch()
            return {}
        raise AssertionError(f'unexpected command {command}')


class FakeDfu:
    def __init__(self, board, name):
        self.board, self.name = board, name
        self.allow_existing_dfu = False

    def write(self, slot, image):
        board = self.board
        assert board.mode in ('app', 'dfu') and (board.mode == 'app' or self.allow_existing_dfu)
        # An app that is up for a few seconds only would vanish during the DFU request.
        assert board.mode == 'dfu' or board.running != 'late-start'
        board.flash = self.name
        board.hold = False
        board.failures = 0
        board.record = None
        board.launch()

    def erase_app(self, slot):
        self.board.flash = None
        self.board.enter('dfu')


class Evidence:
    def __init__(self, root):
        self.root = Path(root)

    def path(self, name):
        return self.root / name


class RecoveryCaseTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.images = {}
        for name in ('normal', *boards.WeActH723.recovery_images):
            path = self.root / f'{name}.bin'
            path.write_bytes(b'\x01' * (100_000 if name in ('normal', 'variant') else 50_000))
            self.images[name] = Image(path, name * 4)
        self.board = FakeBoard(self.images)
        self.rig = self.make_rig(self.board)

    def make_rig(self, board):
        def ota_update(device, path, elf_sha, log=None):
            assert board.mode == 'app' and not board.pending
            board.install(Path(path).stem, board.install_us)
            device.connect(60)
            board.pending = False
            return board.slot

        def wait_dfu(timeout):
            board.advance(int(timeout * US) if board.mode != 'dfu' else 500_000)
            return 'USB1' if board.mode == 'dfu' else None

        return rec.Rig(device=FakeDevice(board), fixture=FakeFixture(board), target=2, led_pin=26,
                       images=self.images, slot=0, dfu=lambda name: FakeDfu(board, name), wait_dfu=wait_dfu,
                       ota_update=ota_update, evidence=Evidence(self.root), capacity=917504,
                       sleep=lambda s: board.advance(int(s * US)), monotonic=lambda: board.now / US)

    def ends_on_a(self):
        self.assertEqual((self.board.running, self.board.slot, self.board.pending), ('normal', 0, False))

    def test_qualification(self):
        result = rec.fixture_qual(self.rig)
        self.assertEqual(len(self.board.pulses), 1)
        self.assertLess(result['uptime_after_us'], 2 * US)

    def test_install_reset_resumes_at_each_offset(self):
        for where in ('early', 'middle', 'late'):
            with self.subTest(where=where):
                result = rec.install_reset(self.rig, where, None)
                self.assertAlmostEqual(result['fraction'], rec.INSTALL_FRACTIONS[where], delta=0.15)
                self.assertEqual(result['resumed_records'], 1)
                self.ends_on_a()
        self.assertAlmostEqual(self.rig.calibration['install_s'], 8.0, delta=1.0)

    def test_install_reset_fails_when_the_loader_does_not_resume(self):
        board = FakeBoard(self.images, resume=False)
        with self.assertRaisesRegex(rec.RecoveryFailed, 'did not resume'):
            rec.install_reset(self.make_rig(board), 'late', None)

    def test_rollback_cases(self):
        result = rec.unconfirmed_rollback(self.rig, None)
        self.assertAlmostEqual(result['rollback_s'], 6.0, delta=1.0)
        self.ends_on_a()
        for where in ('early', 'late'):
            with self.subTest(where=where):
                result = rec.rollback_reset(self.rig, where, None)
                self.assertAlmostEqual(result['fraction'], rec.ROLLBACK_FRACTIONS[where], delta=0.15)
                self.ends_on_a()

    def test_rollback_reset_calibrates_first_when_run_alone(self):
        rec.rollback_reset(self.rig, 'late', None)
        self.assertIn('rollback_s', self.rig.calibration)
        self.ends_on_a()

    def test_erased_app_hold_and_double_reset(self):
        result = rec.erased_app_hold(self.rig, None)
        self.assertEqual(result['hold_blinks'], 2)
        self.assertGreater(result['late_gap_s'], 0.5)
        self.assertLess(result['double_gap_s'], 0.5)
        self.ends_on_a()

    def test_startup_holds(self):
        for mode in ('fault', 'hang', 'late-start'):
            with self.subTest(mode=mode):
                result = rec.startup_hold(self.rig, mode, None)
                self.assertEqual(result['hold_blinks'], rec.HOLD_FAULTS[mode])
                self.ends_on_a()

    def test_startup_hold_fails_without_the_window(self):
        board = FakeBoard(self.images, window=False)
        with self.assertRaisesRegex(rec.RecoveryFailed, 'no DFU window'):
            rec.startup_hold(self.make_rig(board), 'fault', None)

    def test_startup_hold_fails_when_one_nrst_does_not_retry_the_app(self):
        board = FakeBoard(self.images, retry=False)
        with self.assertRaisesRegex(rec.RecoveryFailed, 'did not retry'):
            rec.startup_hold(self.make_rig(board), 'hang', None)

    def test_late_start_holds_only_after_three_starts_of_its_own_length(self):
        result = rec.startup_hold(self.rig, 'late-start', None)
        self.assertGreaterEqual(result['retry_s'], rec.RETRY_MIN_S['late-start'])
        self.ends_on_a()
        # The hang image shows the same code sooner.
        self.rig.dfu = lambda name: FakeDfu(self.board, 'hang' if name == 'late-start' else name)
        with self.assertRaisesRegex(rec.RecoveryFailed, 'did not retry'):
            rec.startup_hold(self.rig, 'late-start', None)

    def test_startup_watchdog(self):
        for mode, task in FakeBoard.TASKS.items():
            with self.subTest(mode=mode):
                result = rec.startup_watchdog(self.rig, mode, None)
                self.assertEqual((result['task'], result['blinks']), (task, 8))
                self.assertGreaterEqual(result['steady_s'], 10)
                self.ends_on_a()

    def test_startup_watchdog_fails_on_another_task_or_a_second_reset(self):
        for change, message in ((dict(task='h723_main'), 'expected the crash record'),
                                (dict(resets_on=True), 'reset again')):
            for mode in FakeBoard.TASKS:
                with self.subTest(mode=mode, change=change):
                    board = FakeBoard(self.images)
                    vars(board).update(change)
                    with self.assertRaisesRegex(rec.RecoveryFailed, message):
                        rec.startup_watchdog(self.make_rig(board), mode, None)

    def test_startup_watchdog_fails_when_the_app_shows_another_code(self):
        self.board.TASKS = dict(FakeBoard.TASKS, starve='link_tx')
        self.board.task = 'link_rx'
        with self.assertRaisesRegex(rec.RecoveryFailed, 'does not show 8 blinks; LED: .*12 blinks'):
            rec.startup_watchdog(self.rig, 'starve', None)

    def test_startup_selftest_reads_the_counter_from_the_led(self):
        self.assertEqual(rec.startup_selftest(self.rig, None), {'boot_counter': [119, 120]})
        self.assertEqual(len(self.board.pulses), 1)
        self.ends_on_a()

    def test_startup_selftest_fails_with_its_stage_and_digits(self):
        for change, message in ((dict(counter_step=0), 'from 118 to 118'), (dict(counter_step=2), 'from 120 to 122'),
                                (dict(groups=(12, 11, 2, 9, 10, 7)), 'failed in stage 11 with error 2907'),
                                (dict(groups=(13, 1, 4, 2)), r'the timing failed \(mount 1, boot counter 42\)'),
                                (dict(groups=(11, 2, 1)), 'formatted the storage'),
                                (dict(groups=(5, 1, 1)), 'LED groups 5 1 1: not a report')):
            with self.subTest(change=change):
                board = FakeBoard(self.images)
                vars(board).update(change)
                with self.assertRaisesRegex(rec.RecoveryFailed, message):
                    rec.startup_selftest(self.make_rig(board), None)

    def test_each_startup_case_fails_with_the_normal_image_in_its_place(self):
        cases = {'late-start': rec.startup_hold, 'starve': rec.startup_watchdog, 'tim5-stall': rec.startup_watchdog,
                 'selftest': lambda rig, mode, log: rec.startup_selftest(rig, log)}
        messages = {'late-start': 'did not hold', 'starve': 'nothing reset the board',
                    'tim5-stall': 'nothing reset the board', 'selftest': 'no report of digit groups'}
        for mode, case in cases.items():
            for name in ('normal', 'variant'):
                with self.subTest(mode=mode, name=name):
                    self.board = FakeBoard(self.images)
                    rig = self.make_rig(self.board)
                    rig.dfu = lambda _, board=self.board, name=name: FakeDfu(board, name)
                    with self.assertRaisesRegex(rec.RecoveryFailed, messages[mode]):
                        case(rig, mode, None)

    def test_a_failed_startup_case_leaves_a_board_that_comes_back(self):
        broken = {'starve': dict(task='h723_main'), 'tim5-stall': dict(resets_on=True),
                  'selftest': dict(groups=(12, 3, 1))}
        for mode, change in broken.items():
            with self.subTest(mode=mode):
                self.board = FakeBoard(self.images)
                vars(self.board).update(change)
                rig = self.make_rig(self.board)
                with self.assertRaises(rec.RecoveryFailed):
                    (rec.startup_selftest(rig, None) if mode == 'selftest' else rec.startup_watchdog(rig, mode, None))
                rec.restore_a(rig, None)
                self.ends_on_a()

    def test_startup_hold_measures_the_hang_retry_from_the_window(self):
        result = rec.startup_hold(self.rig, 'hang', None)
        self.assertGreaterEqual(result['retry_s'], 3 * FakeBoard.HANG_US / US - 1)
        self.ends_on_a()

    def test_erased_app_hold_fails_when_a_late_second_nrst_reaches_dfu(self):
        board = FakeBoard(self.images, window_us=1_500_000)
        with self.assertRaisesRegex(rec.RecoveryFailed, 'reached ROM DFU'):
            rec.erased_app_hold(self.make_rig(board), None)

    def test_restore_returns_to_a_from_what_a_failed_case_leaves(self):
        def erased(board):
            board.flash = None
            board.enter_hold(2)

        def fault_restarting(board):
            board.flash = 'fault'
            board.launch()

        def b_pending(board):
            board.install('variant', board.install_us)
            board.advance(board.install_us + 1_000_000)

        def staged(board):
            board.staged = ('variant', board.install_us)

        def a_other_slot(board):
            board.slot = 1

        def installing(board):
            board.install('variant', 50 * US)  # outlasts the 10 s CDC check and the 45 s hold wait

        def startup_image(name):
            def setup(board):
                board.flash = name
                board.launch()
            setup.__name__ = name
            return setup

        startup = [startup_image(name) for name in ('selftest', 'starve', 'late-start', 'tim5-stall')]
        for setup in (erased, fault_restarting, b_pending, staged, a_other_slot, installing, *startup,
                      lambda board: None):
            with self.subTest(setup=setup.__name__):
                self.board = FakeBoard(self.images)
                setup(self.board)
                rec.restore_a(self.make_rig(self.board), None)
                self.ends_on_a()
                self.assertIsNone(self.board.staged)
                if setup in startup:
                    self.assertEqual(self.board.installs, 0)  # an OTA install would flip the slot
                if setup is installing:
                    self.assertEqual(self.board.pulses, [])  # never a double NRST on a board that is not holding

    def test_restore_does_not_double_nrst_a_running_watchdog_app_that_blinks(self):
        self.board = FakeBoard(self.images)
        self.board.flash = 'tim5-stall'
        self.board.launch()
        # Simulate the first CDC probe failing (app resetting/stalled) while the LED shows 8 app blinks.
        rig = self.make_rig(self.board)
        real_app = rig.app
        calls = 0

        def app(timeout=rec.APP_TIMEOUT_S):
            nonlocal calls
            calls += 1
            if calls == 1:
                raise AssertionError('no CDC yet')
            return real_app(timeout=timeout)

        rig.app = app
        rec.restore_a(rig, None)
        self.ends_on_a()
        self.assertEqual(self.board.pulses, [])
        self.assertEqual(self.board.installs, 0)

    def test_install_time_capacity(self):
        result = rec.install_time_capacity(self.rig, self.root, None)
        self.assertEqual(result['bytes'], 917504 - rec.CAPACITY_MARGIN)
        self.assertIn('fits_reconnect_window', result)
        self.ends_on_a()


if __name__ == '__main__':
    unittest.main()
