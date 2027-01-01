"""What a run tells its client, the client's answers, and the stop (hw_tests design §5).

With `run --events` stdout holds one JSON object for each event and nothing else, and stdin takes one JSON object for
each line: `{"answer": ID, "choice": TEXT}` or `{"stop": true}`. Without it a terminal shows the same events as text.
`host/test/hil/README.md` describes the events.
"""
from __future__ import annotations

from collections import Counter
from contextlib import contextmanager, redirect_stdout
import datetime
import io
import json
import os
import queue
import sys
import threading

from bench.runner import read_lines, take_stdin

from .listing import duration

VERSION = 1  # of the events
LONG_RUN = 'long-run'  # the kinds of questions, with `wiring.KIND`
ATTENDED = 'attended'
POLL_S = .2
CLOSE_S = 10  # for a client to read the last events


class Stopped(Exception):
    """The run was asked to stop."""


class Events:
    """The events of one `run`. With a `stream` each goes there as a line of JSON, else to stdout as text."""

    def __init__(self, stream=None, client=None):
        self.stream, self.client = stream, client
        self.terminal = None  # where the text goes, instead of to `sys.stdout`
        self.questions = []  # every question with its answer, for the report
        self.stopped = None  # why the run has to stop
        self._open = None  # the question that waits for its answer
        self._changed = threading.Condition(threading.RLock())  # guards all of the above

    def emit(self, event, **fields):
        """Tell the client. Never raises for a client that is gone: a restore must not end on that."""
        with self._changed:
            if self.stream is None:
                text = as_text(event, fields)
                if text:
                    self._print(text)
                return
            try:
                self.stream.write(json.dumps(dict(v=VERSION, event=event, time=_now(), **fields)).encode() + b'\n')
            except OSError:
                self.stop('the client closed stdout')

    def _print(self, text):
        try:
            print(text, file=self.terminal, flush=True)
        except OSError:
            self.stop('stdout was closed')

    def note(self, text):
        self.emit('note', text=text)

    def error(self, text):
        self.emit('error', text=str(text))

    def stop(self, reason):
        with self._changed:
            self.stopped = self.stopped or reason
            self._changed.notify_all()

    def check(self):
        """End the run here if it was asked to stop."""
        if self.stopped:
            raise Stopped(self.stopped)

    def ask(self, kind, text, choices, *, case=None, harness=None, alive=lambda: True):
        """Return (choice, who chose it). (None, None) if the run stops first, or `alive()` turns false.

        `harness` is what a dialog shows of the wiring that the question is about.
        """
        with self._changed:
            question = dict(id=len(self.questions) + 1, kind=kind, text=text, choices=list(choices), case=case,
                            harness=harness)
            record = dict(question, asked=_now(), answered=None, choice=None, by=None)
            self.questions.append(record)
            if self.stream is None:
                drop_typed_ahead()
            self.emit('question', **question)
            try:
                if self.stream is None:
                    record['choice'] = self._from_terminal(choices)
                else:
                    self._open = record
                    while record['choice'] is None and not self.stopped and alive():
                        self._changed.wait(POLL_S)
            finally:  # after Ctrl+C too
                self._open = None
                if record['choice'] is not None:
                    record.update(answered=_now(), by='terminal' if self.stream is None else self.client or 'client')
                self.emit('question-closed', id=question['id'], choice=record['choice'], by=record['by'])
            return record['choice'], record['by']

    def _from_terminal(self, choices):
        while True:
            line = sys.stdin.readline()
            if not line:
                self.stop('stdin was closed')
                return None
            if line.strip() in choices:
                return line.strip()
            self._print(f'Type one of: {", ".join(choices)}')

    def listen(self, descriptor):
        """Take the client's lines until its stdin closes, which is a stop too."""
        for line in read_lines(descriptor):
            if line.strip():
                self._take(line.strip())
        self.stop('stdin was closed')

    def _take(self, line):
        try:
            message = json.loads(line)
        except ValueError:
            message = None
        if message == {'stop': True}:
            self.stop('the client asked for it')
        elif not isinstance(message, dict) or set(message) != {'answer', 'choice'}:
            self.error(f'stdin: neither an answer nor a stop: {line[:200]}')
        else:
            with self._changed:
                if self._open is None or message['answer'] != self._open['id'] or self._open['choice'] is not None:
                    self.error(f"stdin: no open question has the ID {message['answer']!r}")
                elif message['choice'] not in self._open['choices']:
                    self.error(f"stdin: {message['choice']!r} is no choice of question {self._open['id']}")
                else:
                    self._open['choice'] = message['choice']
                    self._changed.notify_all()


def _now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='milliseconds')


def drop_typed_ahead():
    """Forget what was typed at the terminal before a question: it can't be an answer to it."""
    if not sys.stdin.isatty():
        return
    if os.name == 'nt':
        import msvcrt

        while msvcrt.kbhit():
            msvcrt.getwch()
    else:
        import termios

        termios.tcflush(sys.stdin, termios.TCIFLUSH)


class Writer:
    """Writes to the client from a thread of its own: one that stops reading holds up neither the run nor a stop."""

    def __init__(self, descriptor, failed):
        self._lines = queue.SimpleQueue()
        self._thread = threading.Thread(target=self._write_all, args=(descriptor, failed), daemon=True)
        self._thread.start()

    def write(self, line):
        self._lines.put(line)

    def close(self):
        self._lines.put(None)
        self._thread.join(CLOSE_S)

    def _write_all(self, descriptor, failed):
        # The descriptor is closed only here: on Windows a close would wait for a write that hangs.
        try:
            while (line := self._lines.get()) is not None:
                while line:
                    line = line[os.write(descriptor, line):]
        except OSError:
            failed('the client closed stdout')
        finally:
            os.close(descriptor)


class _Notes(io.TextIOBase):
    """Stands in for `sys.stdout` of a run: each printed line is a note."""

    def __init__(self, events):
        self.events, self.local = events, threading.local()

    def writable(self):
        return True

    def write(self, text):
        *lines, self.local.pending = (getattr(self.local, 'pending', '') + text).split('\n')
        for line in lines:
            if line.strip():
                self.events.note(line)
        return len(text)


@contextmanager
def event_stream(as_json, client=None):
    """The events of this process's run. With `as_json` they own stdout, and the client's lines stdin.

    What anything else prints becomes a note, so that a closed stdout is a stop there too and never an error. With
    `as_json`, what a child process writes to its stdout goes to stderr.
    """
    if not as_json:
        if isinstance(sys.stdout, io.TextIOWrapper):  # a Windows pipe can't encode every message of a failure
            sys.stdout.reconfigure(errors='replace')
        events = Events()
        events.terminal = sys.stdout
        with redirect_stdout(_Notes(events)):
            yield events
        return
    sys.stdout.flush()
    private = os.dup(1)
    os.dup2(2, 1)
    events = Events(client=client)
    events.stream = Writer(os.dup(private), events.stop)
    try:
        threading.Thread(target=events.listen, args=(take_stdin(),), daemon=True).start()
        with redirect_stdout(_Notes(events)):
            yield events
    finally:
        events.stream.close()
        os.dup2(private, 1)
        os.close(private)


def as_text(event, fields):
    """An event as a line for the terminal, or None for one that says nothing new there."""
    if event == 'plan':
        waiting = Counter('; '.join(case['reasons']) for case in fields['cases'] if case['reasons'])
        boards = ', '.join(board['target'] for board in fields['boards'])
        untimed = f", {fields['untimed']} without a known time" if fields['untimed'] else ''
        return '\n'.join([
            f"{boards}: {len(fields['cases']) - waiting.total()} to run, about {duration(fields['expected_s'])}{untimed}",
            *(f'  {number} not run: {reasons}' for reasons, number in waiting.items())])
    if event == 'question':
        return f"\n{fields['text']} [{'/'.join(fields['choices'])}]"
    if event in ('phase', 'note'):
        return fields['text']
    if event == 'error':
        return f"ERROR {fields['text']}"
    if event == 'case-start':
        return f"  {fields['case']}" + (f" (attempt {fields['attempt']})" if fields['attempt'] > 1 else '')
    if event == 'case-result':
        place = f" ({fields['file']}:{fields['line']})" if fields['file'] else ''
        message = f": {fields['message'].splitlines()[0]}{place}" if fields['message'] else ''
        return f"    {fields['verdict']}, {duration(fields['duration_s'])}{message}"
    return None
