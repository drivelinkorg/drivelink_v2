"""bench.scenario against a thread that plays vdev."""
import os
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from bench import scenario
from bench.scenario import ScenarioRefused, ScenarioTimeout, publish, send


class ScenarioTest(unittest.TestCase):
    def setUp(self):
        self.path = Path(self.enterContext(tempfile.TemporaryDirectory())) / 'scenario'
        self.answer = Path(f'{self.path}.answer')
        self.stop = threading.Event()
        self.lines = []

    def play(self, *answers):
        """Answer each new line with the next of `answers`: a function of its sequence, giving the texts to write."""
        def run():
            for texts in answers:
                while not self.stop.wait(.005):
                    try:
                        line = self.path.read_text(encoding='ascii')
                    except OSError:
                        continue
                    if line not in self.lines:
                        break
                else:
                    return
                self.lines.append(line)
                for text in texts(line.split()[0]):
                    self.answer.write_text(text, encoding='ascii')
                    time.sleep(.05)
        thread = threading.Thread(target=run)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.stop.set)

    def sequences(self):
        return [int(line.split()[0]) for line in self.lines]

    def test_an_accepted_action_returns_the_answer(self):
        self.play(lambda n: [f'SCENARIO {n} imu-motion\n'])
        self.assertEqual(send(self.path, 'imu-motion -0.5'), f'SCENARIO {self.sequences()[0]} imu-motion')
        self.assertEqual(self.lines[0].split(None, 1)[1], 'imu-motion -0.5\n')
        self.assertFalse(self.path.exists())

    def test_a_refusal_raises_with_the_reason(self):
        self.play(lambda n: [f'REFUSED {n} nonsense: unknown action\n'])
        with self.assertRaisesRegex(ScenarioRefused, "'nonsense'.*: unknown action$"):
            send(self.path, 'nonsense')
        self.assertFalse(self.path.exists())

    def test_no_answer_says_that_no_vdev_reads_the_file(self):
        with self.assertRaisesRegex(ScenarioTimeout, 'no vdev reads the scenario file'):
            send(self.path, 'fault', timeout=.1)
        self.assertFalse(self.path.exists())

    def test_a_file_that_cannot_be_removed_does_not_hide_the_result(self):
        denied = PermissionError()
        denied.winerror = 32
        with patch.object(scenario, 'wait_until', side_effect=lambda done, *_, **__: done() or self.fail('kept')), \
                patch.object(Path, 'unlink', side_effect=denied):
            with self.assertRaisesRegex(ScenarioTimeout, 'no vdev reads') as caught:
                send(self.path, 'fault', timeout=.1)
            self.assertRegex(caught.exception.__notes__[0], '^removing .*: another program keeps the file open$')
            os.remove(self.path)  # else the player can take the line that was kept for the next action
            self.play(lambda n: [f'REFUSED {n} nonsense: unknown action\n'])
            with self.assertRaises(ScenarioRefused):
                send(self.path, 'nonsense')

    def test_a_missing_folder_fails_at_once(self):
        with self.assertRaisesRegex(ScenarioTimeout, 'no vdev reads'):
            send(self.path.parent / 'none' / 'scenario', 'fault', timeout=60)

    def test_an_old_answer_is_not_taken(self):
        self.answer.write_text('SCENARIO 1 fault\n', encoding='ascii')
        with self.assertRaises(ScenarioTimeout):
            send(self.path, 'fault', timeout=.1)
        self.play(lambda n: ['REFUSED 1 fault: bad arguments\n', f'SCENARIO {n} fault\n'])
        self.assertRegex(send(self.path, 'fault'), r'^SCENARIO \d+ fault$')

    def test_a_half_written_line_is_read_again(self):
        self.play(lambda n: ['', f'REFUSED {n[:-1]}', f'REFUSED {n} slow', f'REFUSED {n} slow: bad arguments\n'])
        with self.assertRaisesRegex(ScenarioRefused, 'bad arguments$'):
            send(self.path, 'slow x')

    def test_each_sequence_is_above_the_last_one(self):
        self.play(*[lambda n: [f'SCENARIO {n} fault\n']] * 3)
        with patch.object(scenario.time, 'time_ns', side_effect=[5_000_000, 5_000_000, 4_000_000]), \
                patch.object(scenario, '_last_sequence', 0):
            for _ in range(3):
                send(self.path, 'fault')
        self.assertEqual(self.sequences(), [5, 6, 7])

    def test_a_line_that_vdev_would_ignore_is_refused_before_it_is_sent(self):
        for action in ('', ' ', 'fault\n2 stall', 'f\u00e4ult', 'x' * 127):
            with self.subTest(action=action), self.assertRaises(ValueError):
                send(self.path, action)
        self.assertEqual(list(self.path.parent.iterdir()), [])

    def test_publish_retries_while_windows_has_the_file_open(self):
        denied, replace, calls = PermissionError(), Path.replace, []
        denied.winerror = 32

        def busy_once(source, target):
            calls.append(target)
            if len(calls) == 1:
                raise denied
            return replace(source, target)

        with patch.object(Path, 'replace', busy_once):
            publish(self.path, 3, 'fault')
        self.assertEqual((self.path.read_text(encoding='ascii'), len(calls)), ('3 fault\n', 2))

    def test_two_scenario_files_in_a_folder_do_not_share_the_new_one(self):
        one, two = self.path.with_name('board.1'), self.path.with_name('board.2')
        with patch.object(Path, 'replace') as replace:
            publish(one, 1, 'fault')
            publish(two, 1, 'stall')
        self.assertEqual(replace.call_count, 2)
        self.assertEqual({path.name for path in self.path.parent.iterdir()}, {'board.1.new', 'board.2.new'})

    def test_another_permission_error_is_raised(self):
        with patch.object(Path, 'replace', side_effect=PermissionError()), self.assertRaises(PermissionError):
            publish(self.path, 3, 'fault')


if __name__ == '__main__':
    unittest.main()
