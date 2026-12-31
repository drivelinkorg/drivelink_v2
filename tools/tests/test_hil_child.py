"""The runner's control of its child process, against real processes: a stop, an answer, a dead runner.

Here and not in tools/tests/hil, so that CI runs it on Windows too.
"""
from contextlib import redirect_stdout
import io
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import tempfile
import textwrap
import threading
import time
import unittest

TOOLS = Path(__file__).resolve().parents[1]
HOST_TEST = TOOLS.parent / 'host' / 'test'
sys.path[:0] = [str(TOOLS), str(HOST_TEST)]
from bench.runner import RunnerLink, wait_for_child
from hilrun import child

WAIT_S = 30  # for something that takes well under a second on a free machine
START = '''
import os, subprocess, sys, time
from pathlib import Path
from bench.runner import RunnerLink, uninterrupted
folder = Path(sys.argv[1])
link = RunnerLink(folder / 'events.jsonl').start()

def case(body, restore=lambda: None):
    """A case as pytest and `preserve_layout` run it."""
    try:
        with link.in_case():
            try:
                link.emit('running')
                body()
            finally:
                with uninterrupted():
                    restore()
                    link.emit('restored')
    except KeyboardInterrupt:
        link.emit('interrupted')
'''


def until(condition):
    deadline = time.monotonic() + WAIT_S
    while not condition():
        if time.monotonic() > deadline:
            raise AssertionError('timed out')
        time.sleep(.02)


class ChildTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name).resolve()
        self.stop = threading.Event()
        self.events = []

    def script(self, body):
        path = self.folder / 'child.py'
        path.write_text(START + textwrap.dedent(body), encoding='utf-8')
        return [sys.executable, str(path), str(self.folder)]

    def handle(self, event, alive):
        self.events.append(event['event'])
        if event['event'] == 'running':
            self.stop.set()

    def run_child(self, body, *, timeout=WAIT_S, handle=None, grace=child.GRACE_S):
        link = child.Link(self.folder / 'events.jsonl', handle or self.handle, self.stop.is_set, grace)
        return child.run(self.script(body), self.folder / 'log', cwd=self.folder, timeout=timeout, link=link,
                         env={**os.environ, 'PYTHONPATH': str(HOST_TEST)})

    def log_is_closed(self):
        """Whether the child has ended: Windows deletes no file that a process holds open."""
        try:
            (self.folder / 'log').unlink()
        except PermissionError:
            return False
        return True

    def log(self):
        return (self.folder / 'log').read_text(encoding='utf-8')

    def test_a_stop_ends_a_sleeping_case_and_its_layout_is_restored(self):
        began = time.monotonic()
        code = self.run_child('case(lambda: time.sleep(600))')
        self.assertEqual((code, self.events), (0, ['running', 'restored', 'interrupted']), self.log())
        self.assertLess(time.monotonic() - began, WAIT_S)

    def test_a_stop_never_cuts_a_restore_off(self):
        code = self.run_child('''
            def restore():
                link.emit('restoring')
                time.sleep(1)  # the stop arrives here
            case(lambda: None, restore)
            ''', handle=lambda event, alive: (self.events.append(event['event']),
                                              event['event'] == 'restoring' and self.stop.set())[-1] or None)
        self.assertEqual((code, self.events), (0, ['running', 'restoring', 'restored', 'interrupted']), self.log())

    def test_a_cleanup_within_the_grace_is_never_cut_off(self):
        body = '''
            def restore():
                time.sleep(2)
                (folder / 'back').touch()
            case(lambda: time.sleep(600), restore)
            '''
        self.assertNotEqual(self.run_child(body, grace=.5), 0)
        self.assertFalse((self.folder / 'back').exists())
        (self.folder / 'events.jsonl').unlink()
        self.stop.clear()
        self.assertEqual(self.run_child(body, grace=20), 0)
        self.assertTrue((self.folder / 'back').exists())

    def test_a_stop_between_cases_starts_no_further_one(self):
        code = self.run_child('''
            link.emit('running')
            while not link.stopping:
                time.sleep(.01)
            link.emit('between')
            case(lambda: time.sleep(600))
            ''')
        self.assertEqual((code, self.events), (0, ['running', 'between', 'interrupted']), self.log())

    def test_a_child_that_ignores_the_stop_is_killed_with_the_programs_it_started(self):
        beat = self.folder / 'beat'
        code = self.run_child('''
            subprocess.Popen([sys.executable, '-c', f"""if True:
                import time
                while True:
                    open({str(folder / 'beat')!r}, 'a').write('x')
                    time.sleep(.05)
                """])
            while not (folder / 'beat').exists():
                time.sleep(.01)
            link.emit('running')
            while True:
                time.sleep(.1)  # outside a case, so nothing interrupts it
            ''', grace=1)
        self.assertNotEqual(code, 0)
        size = beat.stat().st_size
        time.sleep(.5)
        self.assertEqual(beat.stat().st_size, size)

    def test_an_answer_reaches_the_case_and_a_person_may_take_longer_than_the_timeout(self):
        asked = []

        def answer(event, alive):
            if event['event'] == 'question':
                self.assertTrue(alive())
                time.sleep(4)
                asked.append((event['id'], event['node'], event['text'], event['choices']))
                return dict(answer=event['id'], choice='yes', by='terminal')
            return self.events.append(event)

        code = self.run_child('''
            with link.in_case():
                choice = link.ask('test_x.py::test_x', 'Is the LED on?', ('yes', 'no'))
            link.emit('got', choice=choice, waited=link.waited['test_x.py::test_x'])
            ''', timeout=3, handle=answer)
        self.assertEqual((code, asked), (0, [(1, 'test_x.py::test_x', 'Is the LED on?', ['yes', 'no'])]), self.log())
        self.assertEqual(self.events[0]['choice'], 'yes')
        self.assertGreaterEqual(self.events[0]['waited'], 4)

    def test_a_stop_ends_an_open_question_and_one_that_the_cleanup_asks(self):
        def stop(event, alive):
            self.events.append(event['event'])
            if event['event'] == 'question':
                self.stop.set()

        code = self.run_child('''
            def restore():
                try:
                    link.ask('node', 'Disconnect the wire', ('done',))
                except KeyboardInterrupt:
                    link.emit('no answer')
            case(lambda: link.ask('node', 'Connect the wire', ('done',)), restore)
            ''', handle=stop)
        self.assertEqual((code, self.events), (0, ['running', 'question', 'question', 'no answer', 'restored', 'interrupted']),
                         self.log())

    def test_a_program_of_the_child_gets_no_stdin_of_the_runner(self):
        code = self.run_child('''
            found = subprocess.run([sys.executable, '-c', 'import sys; print(repr(sys.stdin.read()))'], timeout=20,
                                   capture_output=True, text=True)
            link.emit(found.stdout.strip())
            ''')
        self.assertEqual((code, self.events), (0, ["''"]), self.log())

    def test_a_timeout_stops_the_child_and_is_raised(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            self.run_child('case(lambda: time.sleep(600))', timeout=2, handle=lambda event, alive: None)
        self.assertIn('restored', (self.folder / 'events.jsonl').read_text(encoding='utf-8'))

    def test_the_child_restores_and_ends_when_the_runner_is_killed(self):
        argv = self.script('case(lambda: time.sleep(600))')
        # Not the launcher of a Windows venv, whose death leaves the interpreter alive.
        runner = subprocess.Popen([getattr(sys, '_base_executable', sys.executable), '-c', textwrap.dedent(f'''
            from pathlib import Path
            from hilrun import child
            folder = Path({str(self.folder)!r})
            link = child.Link(folder / 'events.jsonl', lambda event, alive: None, lambda: False)
            child.run({argv!r}, folder / 'log', cwd=folder, timeout=600, link=link)
            ''')], env={**os.environ, 'PYTHONPATH': os.pathsep.join([str(TOOLS), str(HOST_TEST)])})
        events = self.folder / 'events.jsonl'
        try:
            until(lambda: events.is_file() and 'running' in events.read_text(encoding='utf-8'))
        finally:
            runner.kill()
            runner.wait()
        until(lambda: 'interrupted' in events.read_text(encoding='utf-8'))
        self.assertIn('restored', events.read_text(encoding='utf-8'))
        until(self.log_is_closed)

    def test_recover_waits_for_the_child_of_a_killed_runner(self):
        batch = self.folder / 'normal-initial'
        batch.mkdir()
        argv = [*self.script('''
            def restore():
                time.sleep(1)
                (folder / 'back').touch()
            case(lambda: time.sleep(600), restore)
            ''')[:-1], str(batch)]
        with (self.folder / 'log').open('w') as log:
            process = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=log, stderr=log,
                                       env={**os.environ, 'PYTHONPATH': str(HOST_TEST)})
        try:
            events = batch / 'events.jsonl'
            until(lambda: events.is_file() and 'running' in events.read_text(encoding='utf-8'))
            with redirect_stdout(io.StringIO()) as shown, self.assertRaisesRegex(RuntimeError, 'still uses the board'):
                wait_for_child(self.folder, timeout=.3)
            process.stdin.close()  # as the end of the runner does
            with redirect_stdout(shown):
                wait_for_child(self.folder, timeout=WAIT_S)
            self.assertTrue((batch / 'back').is_file())
        finally:
            process.kill()
            process.wait()
        self.assertIn('Waiting for process ', shown.getvalue())
        wait_for_child(self.folder, timeout=0)  # none is left

    @unittest.skipIf(os.name == 'nt', 'a console Ctrl+C would reach the test runner too')
    def test_ctrl_c_in_the_runner_lets_the_child_restore(self):
        def interrupt(event, alive):
            self.events.append(event['event'])
            os.kill(os.getpid(), signal.SIGINT)

        with self.assertRaises(KeyboardInterrupt):
            self.run_child('case(lambda: time.sleep(600))', handle=interrupt)
        self.assertIn('restored', (self.folder / 'events.jsonl').read_text(encoding='utf-8'))

    def test_a_line_that_is_still_being_written_waits(self):
        path = self.folder / 'events.jsonl'
        follower = child.Follower(path)
        self.assertEqual(follower.read(), [])
        path.write_bytes(b'{"event": "a"}\n{"event": ')
        self.assertEqual(follower.read(), [dict(event='a')])
        with path.open('ab') as stream:
            stream.write(b'"b"}\n')
        self.assertEqual(follower.read(), [dict(event='b')])
        self.assertEqual(follower.read(), [])


class RunnerLinkTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name).resolve()

    def test_interrupt_during_queue_get_raises_keyboard_interrupt_not_runtime_error(self):
        link = RunnerLink(self.folder / 'events.jsonl')
        lock = threading.Lock()
        calls = 0

        class SimulatedConditionQueue:
            def get(self, timeout=None):
                nonlocal calls
                calls += 1
                with lock:
                    lock.release()
                    link._on_interrupt(signal.SIGINT, None)
                    lock.acquire()
                return None

        link._answers = SimulatedConditionQueue()
        with link.in_case():
            with self.assertRaises(KeyboardInterrupt):
                link.ask('node', 'Connect', ('done',))
        self.assertEqual(calls, 1)

        with link.shielded():
            with self.assertRaises(KeyboardInterrupt):
                link.ask('node', 'Disconnect', ('done',))
        self.assertEqual(calls, 1)

    def test_direct_sigint_without_sentinel_ends_ask(self):
        link = RunnerLink(self.folder / 'events.jsonl')

        class InterruptingEmptyQueue:
            def get(self, timeout=None):
                link._on_interrupt(signal.SIGINT, None)
                raise queue.Empty

        link._answers = InterruptingEmptyQueue()
        with link.in_case():
            with self.assertRaises(KeyboardInterrupt):
                link.ask('node', 'Connect', ('done',))


if __name__ == '__main__':
    unittest.main()
