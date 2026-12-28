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
import sys
import threading

from bench.runner import read_lines, take_stdin

from .listing import duration

VERSION = 1  # of the events
LONG_RUN = 'long-run'  # the kinds of questions
ATTENDED = 'attended'
POLL_S = .2


class Stopped(Exception):
    """The run was asked to stop."""


class Events:
    """The events of one `run`. With an unbuffered binary `stream` they go there as JSON, else to stdout as text."""

    def __init__(self, stream=None, client=None):
        self.stream, self.client = stream, client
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
                    print(text, flush=True)
                return
            line = json.dumps(dict(v=VERSION, event=event, time=_now(), **fields)).encode() + b'\n'
            try:
                while line:
                    line = line[self.stream.write(line):]
            except OSError:
                self.stop('the client closed stdout')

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

    def ask(self, kind, text, choices, *, case=None, alive=lambda: True):
        """Return (choice, who chose it). (None, None) if the run stops first, or `alive()` turns false."""
        with self._changed:
            question = dict(id=len(self.questions) + 1, kind=kind, text=text, choices=list(choices), case=case)
            record = dict(question, asked=_now(), answered=None, choice=None, by=None)
            self.questions.append(record)
            self.emit('question', **question)
            if self.stream is None:
                choice, by = self._from_terminal(choices), 'terminal'
            else:
                self._open = record
                while record['choice'] is None and not self.stopped and alive():
                    self._changed.wait(POLL_S)
                self._open, choice, by = None, record['choice'], self.client or 'client'
            if choice is None:
                by = None
            record.update(answered=choice and _now(), choice=choice, by=by)
            self.emit('question-closed', id=question['id'], choice=choice, by=by)
            return choice, by

    def _from_terminal(self, choices):
        while True:
            line = sys.stdin.readline()
            if not line:
                self.stop('stdin was closed')
                return None
            if line.strip() in choices:
                return line.strip()
            print(f'Type one of: {", ".join(choices)}', flush=True)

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


class _Notes(io.TextIOBase):
    """Stands in for `sys.stdout` of a run with events: each printed line is a note."""

    def __init__(self, events):
        self.events, self.pending = events, ''

    def writable(self):
        return True

    def write(self, text):
        *lines, self.pending = (self.pending + text).split('\n')
        for line in lines:
            if line.strip():
                self.events.note(line)
        return len(text)


@contextmanager
def event_stream(as_json, client=None):
    """The events of this process's run. With `as_json` they own stdout, and the client's lines stdin.

    What anything else prints becomes a note, and what a child process writes to its stdout goes to stderr.
    """
    if not as_json:
        yield Events()
        return
    sys.stdout.flush()
    private = os.dup(1)
    os.dup2(2, 1)
    try:
        with open(os.dup(private), 'wb', buffering=0) as stream:
            events = Events(stream, client)
            threading.Thread(target=events.listen, args=(take_stdin(),), daemon=True).start()
            with redirect_stdout(_Notes(events)):
                yield events
    finally:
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
