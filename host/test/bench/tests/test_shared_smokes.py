"""The whole bodies of the shared smokes on a made-up board of each kind (hw_tests T8).

The H723's USB port goes away at each reboot and comes back under another name, so a smoke may use only the
device it was given.
"""
import contextlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

from bench.boards import ADAPTERS
from bench.tests.mock_board import Clock, MockBoard
import capture_smoke
import hardware_smoke
import identity_smoke
import imu_smoke
import loop_affinity_smoke
import motor_smoke
import testgen_smoke
import time_smoke

SMOKES = (capture_smoke, hardware_smoke, identity_smoke, imu_smoke, loop_affinity_smoke, motor_smoke, testgen_smoke, time_smoke)


class SharedSmokesTest(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.clock = Clock()
        for name in (*(module.__name__ for module in SMOKES if hasattr(module, 'time')), 'bench.wait', 'bench.feed'):
            self.enterContext(patch(f'{name}.time', self.clock))
        for module in SMOKES:
            # A device of its own would keep the endpoint it was given.
            self.enterContext(patch.object(module, 'Device', side_effect=AssertionError('the smoke opened its own device')))
        for name in ('require_bench_access', 'require_board_access'):
            self.enterContext(patch(f'bench.layout.{name}'))
        self.enterContext(patch.dict('os.environ', DRIVELINK_HIL_LAYOUT_RECOVERY=str(self.folder / 'layout.json')))

    def on_every_board(self, body, **options):
        for kind in ADAPTERS:
            board = MockBoard(kind, self.clock, **options)
            with self.subTest(kind=kind), contextlib.redirect_stdout(io.StringIO()):
                body(board)
                self.assert_restored(board)

    def assert_restored(self, board):
        self.assertEqual([label for label, _ in board.saved.values()], ['control', 'sensor'])
        self.assertEqual((board.saved_values[5, 0, 1], board.arm, board.subs, board.group), (1000, 0, {}, None))
        self.assertGreater(board.port, 8)  # it rebooted at least twice

    def test_hardware(self):
        self.on_every_board(lambda board: hardware_smoke.run('cli', None, cli=board))

    def test_identity_gives_the_probe_the_port_of_the_last_boot(self):
        def body(board):
            def probe(argv, **_):
                self.assertEqual(argv, ['async_probe', f'serial://COM{board.port}' if board.usb else 'serial://COM7'])
                return Mock(returncode=0, stdout='')

            with patch('identity_smoke.subprocess.run', side_effect=probe) as run:
                identity_smoke.run('cli', None, probe='async_probe', cli=board)
            run.assert_called_once()

        self.on_every_board(body)

    def test_imu_missing_reads_the_stage_after_the_port_is_back(self):
        for model, stage in (('bno055', 2), ('mpu6050', 5)):
            def body(board, model=model, stage=stage):
                board.stage = stage
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    imu_smoke.run('cli', None, modules='real', missing_sensor=True, model=model, cli=board)
                self.assertIn(f'InitFailed stage {stage}', out.getvalue())
                board.stage = 1
                with self.assertRaises(AssertionError):
                    imu_smoke.run('cli', None, modules='real', missing_sensor=True, model=model, cli=board)

            self.on_every_board(body)

    def test_capture(self):
        self.on_every_board(lambda board: capture_smoke.run('cli', None, min_capture=board.board.min_capture_bytes, cli=board))

    def test_testgen(self):
        def body(board):
            report = self.folder / 'testgen.json'
            testgen_smoke.run('cli', None, report=str(report), cli=board)
            self.assertEqual(json.loads(report.read_text(encoding='utf-8'))['endpoint'], board.endpoint)

        self.on_every_board(body)

    def test_the_captures_fit_the_ring_of_each_board(self):
        vdev = 2 << 20
        for capacity, testgen, wide in ((1 << 16, (2, 1500, 125, 8), (1, 1024, 0, 16)), (1 << 17, (1, 3000, 250, 8), (1, 2000, 0, 16)),
                                        (vdev, (1, 3000, 250, 8), (1, 2000, 0, 16))):
            board = MockBoard('h723', self.clock, capacity=capacity)
            with self.subTest(capacity=capacity), contextlib.redirect_stdout(io.StringIO()):
                capture_smoke.run('cli', None, cli=board)
                self.assertEqual(board.asked[-1], ('manual', *wide))  # the longest tick with 16 refs
                testgen_smoke.run('cli', None, cli=board)
                self.assertEqual([asked[1:] for asked in board.asked if asked[0] == 'testgen_start'], [testgen] * 2)
        with self.assertRaisesRegex(AssertionError, 'ring is too small'):
            capture_smoke.run('cli', None, min_capture=ADAPTERS['h723'].min_capture_bytes,
                              cli=MockBoard('h723', self.clock, capacity=(1 << 16) - 4))

    def test_testgen_reads_a_chirp_that_starts_between_two_samples(self):
        """Its first sample is then a tick after the start, which the reply to the command can delay."""
        for late_us, message in ((0, None), (80, None), (400, None), (700, 'AssertionError')):
            late, failed = set(), set()
            for call_s in (.05, .0503, .0507):
                board = MockBoard('h723', self.clock)
                board.CALL_S, board.late_start_us = call_s, late_us
                try:
                    with contextlib.redirect_stdout(io.StringIO()):
                        testgen_smoke.run('cli', None, cli=board)
                except AssertionError:
                    failed |= board.late
                late |= board.late
            with self.subTest(late_us=late_us):
                self.assertEqual((late, failed), ({0, 1}, {1} if message else set()))

    def test_a_tick_over_the_loop_period_fails_at_any_divider(self):
        for smoke in (capture_smoke, testgen_smoke):
            for kind in ADAPTERS:
                board = MockBoard(kind, self.clock)
                board.tick_us = 1100  # below the 2 ms between two samples of the H723
                with self.subTest(smoke=smoke.__name__, kind=kind), self.assertRaises(AssertionError), \
                        contextlib.redirect_stdout(io.StringIO()):
                    smoke.run('cli', None, cli=board)

    def stacks(self, board):
        report = self.folder / 'stacks.json'
        loop_affinity_smoke.run('cli', None, check_stacks=True, bench=board.bench, report=str(report), cli=board,
                                tasks=board.board.fixed_tasks)
        return json.loads(report.read_text(encoding='utf-8'))['stacks']

    def test_stacks_cover_every_task_of_the_board_and_both_added_loops(self):
        def body(board):
            began = self.clock.now
            found = self.stacks(board)
            self.assertGreater(self.clock.now - began, 35)
            self.assertLessEqual(board.board.fixed_tasks | {f'core_loop_{loop}' for loop in range(4)}, set(found))

        for bench in (False, True):
            self.on_every_board(body, bench=bench)

    def test_a_low_stack_of_any_task_fails(self):
        for kind, board in ADAPTERS.items():
            for task in (*board.fixed_tasks, 'core_loop_0', 'core_loop_3'):
                with self.subTest(kind=kind, task=task), self.assertRaisesRegex(AssertionError, 'stack high-water'), \
                        contextlib.redirect_stdout(io.StringIO()):
                    self.stacks(MockBoard(kind, self.clock, free={task: 1024}))

    def test_the_stall_shows_what_the_board_can_show(self):
        def stall(board, **more):
            motor_smoke.run('cli', None, cli=board, **{'stall_ms': board.board.stall_ms,
                                                       'status_during_stall': board.board.status_during_stall, **more})

        self.on_every_board(stall, bench=True)
        for options, more, message in (
                (dict(kind='h723'), dict(status_during_stall=True), 'not provably the monitor'),  # no frame came during it
                (dict(kind='h723', faults=False), {}, 'no Fault'), (dict(kind='esp32s3', faults=False), {}, 'no Fault')):
            board = MockBoard(clock=self.clock, bench=True, **options)
            with self.subTest(**options), contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaisesRegex(AssertionError, message):
                    stall(board, **more)
                self.assert_restored(board)

    def test_motor(self):
        self.on_every_board(lambda board: motor_smoke.run('cli', None, cli=board))


if __name__ == '__main__':
    unittest.main()
