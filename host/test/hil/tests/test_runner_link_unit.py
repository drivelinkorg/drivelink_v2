"""The harness as the child of the runner: its events, a stop, and a question to the person at the bench."""
from __future__ import annotations

import json
import os
from pathlib import Path
import sys
import time

import pytest

HIL_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = HIL_DIR.parents[2]
sys.path.append(str(REPO_ROOT / 'tools'))  # last: there `hil` is the runner, here it is this folder

from hilrun import child

CASES = """
from pathlib import Path
import time

import pytest

from bench.wait import wait_until
import conftest

def log(text):
    with open('order', 'a') as stream:
        stream.write(text + ' ')

@pytest.fixture
def layout():
    yield
    log('restored' if conftest.RESULTS.is_file() is False else 'restored-too-late')

@pytest.mark.hil(group='core', targets=('vdev',))
def test_a():
    pass

@pytest.mark.hil(group='core', targets=('vdev',))
def test_b():
    wait_until(lambda: False, 'an answer', timeout=0)

@pytest.mark.hil(group='core', targets=('vdev',))
def test_c(layout):
    time.sleep(600)

@pytest.mark.hil(group='core', targets=('vdev',))
def test_d():
    log('started-after-the-stop')

@pytest.mark.hil(group='core', attended=True, targets=('vdev',))
def test_led(person):
    log(person.ask('Is the LED on?', ('yes', 'no')))
"""


def _run(tmp_path: Path, handle, *options: str, code: str = CASES, stopped=lambda: False) -> int:
    evidence = tmp_path / 'evidence'
    evidence.mkdir()
    (tmp_path / 'conftest.py').write_text(
        f'from pathlib import Path\nfrom hil.conftest import *\nRESULTS = Path({str(evidence / "session.json")!r})\n',
        encoding='utf-8')
    (tmp_path / 'test_sample.py').write_text(code, encoding='utf-8')
    argv = [sys.executable, '-m', 'pytest', '-c', str(HIL_DIR / 'pytest.ini'), '--rootdir', str(tmp_path),
            '--confcutdir', str(tmp_path), '-s', '--evidence', str(evidence), *options]
    link = None
    if handle:
        argv += ['--runner-events', str(tmp_path / 'events.jsonl')]
        link = child.Link(tmp_path / 'events.jsonl', handle, stopped)
    return child.run(argv, tmp_path / 'log', cwd=tmp_path, timeout=60, link=link,
                     env={**os.environ, 'PYTHONPATH': str(HIL_DIR.parent)})


def _session(tmp_path: Path) -> dict:
    return json.loads((tmp_path / 'evidence' / 'session.json').read_text(encoding='utf-8'))


def _order(tmp_path: Path) -> str:
    path = tmp_path / 'order'
    return path.read_text(encoding='utf-8').strip() if path.is_file() else ''


def test_a_stop_cuts_the_case_off_restores_its_layout_and_starts_no_other(tmp_path: Path) -> None:
    seen = []

    def handle(record, alive):
        seen.append(record)

    code = _run(tmp_path, handle, 'test_sample.py',
                stopped=lambda: bool(seen) and (seen[-1]['event'], seen[-1]['node'][-1]) == ('case-start', 'c'))
    log = (tmp_path / 'log').read_text(encoding='utf-8')
    assert [(record['event'], record['node'].split('::')[1]) for record in seen] == [
        ('case-start', 'test_a'), ('case-end', 'test_a'), ('case-start', 'test_b'), ('case-end', 'test_b'),
        ('case-start', 'test_c')], log
    assert code == 2, log
    assert _order(tmp_path) == 'restored'  # and only then the results were written
    results = _session(tmp_path)['results']
    assert [phase['outcome'] for phase in results['test_sample.py::test_a']] == ['passed'] * 3
    passed, failed = seen[1], seen[3]
    assert passed['phases'] == results['test_sample.py::test_a']
    assert (passed['deferred'], passed['guard_error'], passed['waited_s']) == ([], None, 0)
    failure = next(phase for phase in failed['phases'] if phase['outcome'] == 'failed')
    assert 'timed out waiting for' in failure['message']
    assert failure['file'] == 'host/test/bench/wait.py'  # the last line of ours that it passed through
    assert failure['line'] > 1


def test_a_person_answers_a_case_only_with_attended(tmp_path: Path) -> None:
    asked = []

    def answer(record, alive):
        if record['event'] == 'question':
            asked.append((record['node'], record['text'], record['choices']))
            time.sleep(.05)  # Python 3.12's clock on Windows steps by 16 ms
            return dict(answer=record['id'], choice='yes', by='terminal')
        return None

    for name, handle, options in (('direct', None, ()), ('direct with the option', None, ('--attended',)),
                                  ('runner', answer, ())):
        folder = tmp_path / name
        folder.mkdir()
        assert _run(folder, handle, 'test_sample.py::test_led', *options) == 0
        assert not asked
        assert _order(folder) == ''
        deferred = json.loads((folder / 'evidence' / 'deferred.json').read_text(encoding='utf-8'))['deferred']
        assert 'needs a person' in deferred[0]['reasons'][0]
    folder = tmp_path / 'attended'
    folder.mkdir()
    assert _run(folder, answer, 'test_sample.py::test_led', '--attended') == 0
    assert asked == [('test_sample.py::test_led', 'Is the LED on?', ['yes', 'no'])]
    assert _order(folder) == 'yes'
    assert _session(folder)['waited']['test_sample.py::test_led'] > 0


def test_a_case_that_asks_a_person_has_to_say_so(tmp_path: Path) -> None:
    code = "import pytest\n@pytest.mark.hil(group='core', targets=('vdev',))\ndef test_led(person):\n    pass\n"
    assert _run(tmp_path, None, 'test_sample.py', code=code) == pytest.ExitCode.USAGE_ERROR
    assert 'needs attended=True' in (tmp_path / 'log').read_text(encoding='utf-8')
