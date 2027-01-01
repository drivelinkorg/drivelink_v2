"""One pytest session of a run: its events as they come, and what each case did (hw_tests design §5).

The child writes a record when a case starts, when it ends and when it asks a question
(`host/test/bench/runner.py`, `host/test/hil/conftest.py`).
"""
from __future__ import annotations

import datetime
import time

from bench import read_json

from .child import GRACE_S, Link
from .events import ATTENDED
from .selection import case_id


def utc(seconds):
    """A time of the pytest child, in the form of the report's own."""
    return datetime.datetime.fromtimestamp(seconds, datetime.timezone.utc).isoformat()


def attempt_result(directory, batch, row, session, deferred):
    node = row['id']
    phases = session['results'].get(node, [])
    outcomes = {phase['phase']: phase['outcome'] for phase in phases}
    if node in deferred:
        verdict = 'deferred'
    elif node in session['guard_errors'] or outcomes.get('setup') == 'failed' or outcomes.get('teardown') == 'failed':
        verdict = 'error'
    elif outcomes.get('call') == 'failed':
        verdict = 'fail'
    elif outcomes == {'setup': 'passed', 'call': 'passed', 'teardown': 'passed'}:
        verdict = 'pass'
    else:
        verdict = 'error'
    metrics = {}
    files = [(batch / name).relative_to(directory).as_posix()
             for name in ('junit.xml', 'pytest.log', 'cli.jsonl', 'save-failures.jsonl') if (batch / name).is_file()]
    for record in batch.glob('*/evidence.json'):
        evidence = read_json(record)
        if evidence['nodeid'] != node:
            continue
        metrics.update(evidence['metrics'])
        files.append(record.relative_to(directory).as_posix())
        for name in evidence['files']:
            path = (record.parent / name).resolve()
            if path.is_relative_to(directory.resolve()) and path.is_file():
                files.append(path.relative_to(directory).as_posix())
            elif verdict == 'pass':
                verdict = 'error'
    waited = session.get('waited', {}).get(node, 0)
    return {'verdict': verdict, 'started': utc(phases[0]['start']) if phases else None,
            'ended': utc(phases[-1]['stop']) if phases else None,
            'duration_s': sum(p['duration_s'] for p in phases) - waited, 'waiting_s': waited,
            'phases': phases, 'reasons': deferred.get(node, []), 'metrics': metrics,
            'evidence': files, 'batch': batch.name}


class Session:
    """Follows the child for the client, and tells the runner how each of its `rows` went."""

    def __init__(self, events, target, directory, batch, rows):
        self.events, self.target, self.directory, self.batch = events, target, directory, batch
        self.rows = {row['id']: row for row in rows}
        self.running, self.started = None, None  # the case that has started and not ended, and when
        self.ended = {}  # node ID -> its attempt
        self.guard_errors = {}

    def link(self, grace=GRACE_S):
        return Link(self.batch / 'events.jsonl', self.handle, lambda: self.events.stopped, grace)

    def _id(self, node):
        return case_id(self.target, node, self.rows[node]['image'])

    def handle(self, record, alive):
        """Pass a record of the child on. Returns the answer to a question."""
        node = record['node']
        if record['event'] == 'case-start':
            self.running, self.started = node, record['time']
            self.events.emit('case-start', case=self._id(node), attempt=self._attempt(node))
        elif record['event'] == 'case-end':
            session = dict(results={node: record['phases']}, waited={node: record['waited_s']},
                           guard_errors={node: record['guard_error']} if record['guard_error'] else {})
            deferred = {node: record['deferred']} if record['deferred'] else {}
            attempt = attempt_result(self.directory, self.batch, self.rows[node], session, deferred)
            self.running, self.ended[node] = None, attempt
            self._tell(node, attempt)
        elif record['event'] == 'question':
            choice, by = self.events.ask(ATTENDED, record['text'], record['choices'], case=self._id(node), alive=alive)
            if choice is not None:
                return dict(answer=record['id'], choice=choice, by=by)
        return None

    def _attempt(self, node):
        return len(self.rows[node]['attempts']) + 1

    def _tell(self, node, attempt):
        failure = next((phase for phase in attempt['phases'] if phase['outcome'] == 'failed'), {})
        self.events.emit(
            'case-result', case=self._id(node), attempt=self._attempt(node), verdict=attempt['verdict'],
            final=attempt['verdict'] != 'fail' or self._attempt(node) == 2,
            **{name: attempt[name] for name in ('started', 'ended', 'duration_s', 'waiting_s')},
            message=failure.get('message') or '; '.join(attempt['reasons']) or None,
            file=failure.get('file'), line=failure.get('line'),
            evidence=[str(self.directory / name) for name in attempt['evidence']])

    def attempts(self):
        """The attempts of a session that ran to its end, from the files that pytest left."""
        session = read_json(self.batch / 'session.json')
        self.guard_errors = session['guard_errors']
        deferred = {item['nodeid']: item['reasons'] for item in read_json(self.batch / 'deferred.json')['deferred']}
        return {node: attempt_result(self.directory, self.batch, row, session, deferred)
                for node, row in self.rows.items() if node in session['results'] or node in deferred}

    def attempts_so_far(self, verdict='stopped', reason='the run was stopped'):
        """The attempts of a session that was cut off: the cases that ended, and with `verdict` the one that ran."""
        if self.running is None:
            return self.ended
        node, now = self.running, time.time()
        attempt = attempt_result(self.directory, self.batch, self.rows[node], dict(results={}, guard_errors={}), {})
        attempt.update(verdict=verdict, started=utc(self.started), ended=utc(now), duration_s=now - self.started,
                       reasons=[reason])
        self._tell(node, attempt)
        return {**self.ended, node: attempt}
