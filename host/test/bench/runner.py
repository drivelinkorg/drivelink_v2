"""The pytest child's side of a run of `tools/hil.py`: its events, the answers it gets, and a stop.

The child appends one JSON object for each line to a file that the runner follows. The runner writes JSON lines to the
child's stdin: `{"answer": ID, "choice": TEXT, "by": NAME}` and `{"stop": true}`. A closed stdin is a stop too: the
runner is gone.

A stop interrupts the running case like Ctrl+C, so its fixtures restore the layout. It never interrupts them: not a
teardown, and not `preserve_layout` while it restores.
"""
from __future__ import annotations

from contextlib import contextmanager
import json
import os
from pathlib import Path
import queue
import signal
import threading
import time

CHILD_LOCK = 'child.lock'  # beside the child's events; it holds this for as long as it lives
CHILD_GONE_S = 120  # for the child of a killed runner to put the board back

_link: RunnerLink | None = None  # of this process


def take_stdin():
    """Move this process's stdin to a descriptor of its own and leave the null device in its place.

    A program started later then inherits the null device. On Windows one that inherits a pipe hangs at its start
    while another thread waits for data on that pipe.
    """
    private = os.dup(0)
    null = os.open(os.devnull, os.O_RDONLY)
    os.dup2(null, 0)
    os.close(null)
    return private


def read_lines(descriptor):
    """Yield the lines that arrive on a descriptor until it closes.

    With raw reads: a thread that waits inside a buffered stream makes the interpreter abort at its exit.
    """
    pending = b''
    while True:
        try:
            data = os.read(descriptor, 65536)
        except OSError:
            data = b''
        if not data:
            break
        *lines, pending = (pending + data).split(b'\n')
        yield from (line.decode('utf-8', 'replace') for line in lines)
    if pending:
        yield pending.decode('utf-8', 'replace')


def _hold(stream):
    """Lock an open file until it is closed, which the end of the process does too. Raises OSError if it is held."""
    if os.name == 'nt':
        import msvcrt

        stream.seek(1 << 20)  # behind the text, which a held range makes unreadable
        msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        import fcntl

        fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)


def wait_for_child(directory, timeout=CHILD_GONE_S):
    """Wait until no pytest child of this run is left.

    One whose runner was killed ends by itself, but first it restores the layout and still uses the board.
    """
    deadline = time.monotonic() + timeout
    for path in Path(directory).glob(f'*/{CHILD_LOCK}'):
        waited = False
        while True:
            with path.open('r+b') as stream:
                try:
                    _hold(stream)
                    break
                except OSError:
                    pass
            pid = path.read_text(encoding='utf-8')
            if time.monotonic() > deadline:
                raise RuntimeError(f'process {pid} of the killed run still uses the board; end it, then recover again')
            if not waited:
                print(f'Waiting for process {pid} of the killed run, which puts the board back', flush=True)
                waited = True
            time.sleep(.1)


class RunnerLink:
    def __init__(self, path):
        self.path = Path(path)
        self.stopping = False
        self.on_stop = lambda: None  # keeps further cases from starting
        self.waited = {}  # node ID -> seconds that a person took
        self._interrupted = False
        self._in_case = False
        self._shields = 0
        self._answers = queue.SimpleQueue()
        self._questions = 0

    def start(self, descriptor=None):
        """Listen for the runner. In the main thread, which a stop interrupts."""
        global _link
        _link = self
        self._lock = self.path.with_name(CHILD_LOCK).open('w', encoding='utf-8')
        self._lock.write(str(os.getpid()))
        self._lock.flush()
        _hold(self._lock)
        signal.signal(signal.SIGINT, self._on_interrupt)
        threading.Thread(target=self._listen, args=(take_stdin() if descriptor is None else descriptor,),
                         daemon=True).start()
        return self

    def emit(self, event, **fields):
        with self.path.open('a', encoding='utf-8', newline='\n') as stream:
            stream.write(json.dumps(dict(event=event, **fields)) + '\n')

    def _listen(self, descriptor):
        for line in read_lines(descriptor):
            try:
                message = json.loads(line)
            except ValueError:
                continue
            if message.get('stop'):
                break
            self._answers.put(message)
        self.stopping = True
        self._answers.put(None)
        # A real signal: `_thread.interrupt_main` doesn't wake a `time.sleep`.
        if os.name == 'nt':
            signal.raise_signal(signal.SIGINT)
        else:
            signal.pthread_kill(threading.main_thread().ident, signal.SIGINT)

    def _on_interrupt(self, _signum, _frame):
        self.stopping = True
        self.on_stop()
        self._interrupt()

    def _interrupt(self):
        """Raise KeyboardInterrupt in the running case, once. A second one would cut off its fixtures."""
        if self.stopping and self._in_case and not self._shields and not self._interrupted:
            self._interrupted = True
            raise KeyboardInterrupt('the run was stopped')

    @contextmanager
    def in_case(self):
        """The part of a case that a stop may interrupt: its setup and its call."""
        self._in_case = True
        try:
            self._interrupt()
            yield
        finally:
            self._in_case = False

    @contextmanager
    def shielded(self):
        self._shields += 1
        try:
            yield
        finally:
            self._shields -= 1
        self._interrupt()

    def ask(self, node, text, choices):
        """Ask the person at the bench and return the choice. Their time is kept apart from the case's."""
        self._questions += 1
        number, began = self._questions, time.monotonic()
        self.emit('question', id=number, node=node, text=text, choices=list(choices))
        try:
            while True:
                # Shield the wait: a signal raising inside queue.get can leave its lock unlocked (RuntimeError),
                # and the timeout lets a direct SIGINT without a stdin sentinel still end the wait.
                with self.shielded():
                    if self.stopping:
                        answer = None
                    else:
                        try:
                            answer = self._answers.get(timeout=.1)
                        except queue.Empty:
                            continue
                if answer is None or self.stopping:
                    self._interrupt()
                    raise KeyboardInterrupt('the run was stopped')
                if answer.get('answer') == number:
                    return answer['choice']
        finally:
            self.waited[node] = self.waited.get(node, 0) + time.monotonic() - began


@contextmanager
def uninterrupted():
    """Hold back a stop of the runner until the block has ended."""
    if _link is None:
        yield
    else:
        with _link.shielded():
            yield
