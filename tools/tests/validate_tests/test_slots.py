"""Tests for slots.py, the build slots shared by every validate.py on a PC."""
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest import mock

from . import _helpers  # noqa: F401  (puts tools/ on sys.path)
from validation import config, runner, slots


class SlotCountTest(unittest.TestCase):
    def test_default_limit_variable_and_ci(self):
        with mock.patch.object(config, 'CI', False):
            self.assertEqual(slots.slot_count({}), config.DEFAULT_MAX_BUILDS)
            self.assertEqual(slots.slot_count({slots.VARIABLE: '3'}), 3)
            self.assertEqual(slots.slot_count({slots.VARIABLE: '0'}), 0)
        with mock.patch.object(config, 'CI', True):
            self.assertEqual(slots.slot_count({}), 0)
            self.assertEqual(slots.slot_count({slots.VARIABLE: '1'}), 1)

    def test_a_bad_value_is_refused(self):
        for value in ('two', '-1', '1.5'):
            with self.subTest(value=value), self.assertRaises(config.Unavailable):
                slots.slot_count({slots.VARIABLE: value})

    def test_the_folder_is_beside_the_shared_cache(self):
        with mock.patch.object(config, 'WINDOWS', True):
            self.assertEqual(slots.slot_dir({'LOCALAPPDATA': 'C:/L'}), Path('C:/L/drivelink/build-slots'))
        with mock.patch.object(config, 'WINDOWS', False):
            self.assertEqual(slots.slot_dir({'HOME': '/home/u'}), Path('/home/u/.cache/drivelink/build-slots'))


class BuildSlotTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)

    def test_no_more_than_count_holders_at_once_and_waiters_are_told(self):
        lock = threading.Lock()
        holding, most, waits, numbers, errors = [0], [0], [], [], []
        started = threading.Barrier(5)

        def work():
            try:
                started.wait(5)
                with slots.build_slot(2, self.dir, poll=0.01, on_wait=lambda: waits.append(1)) as number:
                    with lock:
                        numbers.append(number)
                        holding[0] += 1
                        most[0] = max(most[0], holding[0])
                    time.sleep(0.2)
                    with lock:
                        holding[0] -= 1
            except Exception as error:  # reported below: a thread's failure is not the test's
                errors.append(error)

        threads = [threading.Thread(target=work) for _ in range(5)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join(10)
        self.assertEqual(errors, [])
        self.assertEqual(len(numbers), 5)
        self.assertEqual(set(numbers), {0, 1})
        self.assertEqual(most[0], 2)
        self.assertGreaterEqual(len(waits), 1)

    def test_a_slot_is_freed_when_its_holder_fails(self):
        with self.assertRaises(RuntimeError), slots.build_slot(1, self.dir, poll=0.01):
            raise RuntimeError('build failed')
        with slots.build_slot(1, self.dir, poll=0.01) as number:
            self.assertEqual(number, 0)

    def test_zero_slots_never_lock(self):
        with slots.build_slot(0, self.dir) as number:
            self.assertIsNone(number)
        self.assertEqual(list(self.dir.iterdir()), [])


class RunCheckSlotTest(unittest.TestCase):
    def test_build_steps_hold_a_slot_and_record_the_wait_tests_do_not(self):
        held = []

        class Slot:
            def __init__(self, kind):
                self.kind = kind

            def __enter__(self):
                held.append(self.kind)

            def __exit__(self, *exc):
                return False

        steps = [config.Step('build', ['b'], kind='build'), config.Step('test', ['t'], kind='test')]
        timings = []
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(config, 'OUT', Path(folder)), \
                mock.patch.object(runner, 'run_step', return_value=False), \
                mock.patch.object(slots, 'build_slot', side_effect=lambda **_: Slot('build')) as slot:
            runner.run_check(config.Check('x', 'x', None), steps, {}, False, timings)
        self.assertEqual(slot.call_count, 1)
        self.assertEqual(held, ['build'])
        self.assertIn('slot_wait_seconds', timings[0])
        self.assertNotIn('lock_wait_seconds', timings[0])
        self.assertNotIn('slot_wait_seconds', timings[1])
        self.assertEqual(timings[1]['lock_wait_seconds'], 0)  # nothing else ran


if __name__ == '__main__':
    unittest.main()
