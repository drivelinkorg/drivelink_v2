"""Stands in for tools/hil.py in the test's workspace. It replays the recordings and touches no board.

Each start is a line in calls.jsonl. A run by ID of `test_capture` stays in that case until a stop or a closed stdin. Then
it takes RESTORE_S and leaves its end in calls.jsonl too. A run with `test_encoder`, the wired case, asks about the wiring.
After a yes, that case fails and leaves its board changed. The list says that only everything runs `test_stall`.
"""
import json
from pathlib import Path
import sys
import time

FOLDER = Path(__file__).resolve().parent
HELD = 's3 test_capture.py::test_capture@normal'
BROKEN = 's3 test_encoder.py::test_encoder@normal'
FULL_ONLY = 's3 test_stall.py::test_stall@bench'
RESTORE_S = 12  # longer than VS Code leaves a stopped run open


def log(**entry):
    with (FOLDER / 'calls.jsonl').open('a', encoding='utf-8') as stream:
        stream.write(json.dumps(entry) + '\n')


def option(name):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else None


def show_list():
    found = json.loads((FOLDER / 'list.json').read_text(encoding='utf-8'))
    for case in (case for target in found['targets'] for case in target['cases'] if case['id'] == FULL_ONLY):
        case['full_only'] = True
    if '--failed' in sys.argv:
        for target in found['targets']:
            target['cases'] = [case for case in target['cases'] if case['last'] and case['last']['verdict'] == 'fail']
    print(json.dumps(found))


def emit(event):
    print(json.dumps(event), flush=True)


def hold(ids):
    """Wait in the case, then end as a stopped run does."""
    line = sys.stdin.readline()
    time.sleep(RESTORE_S)
    log(restored=ids, after=line.strip() or 'closed stdin')
    emit(dict(v=1, event='case-result', case=HELD, attempt=1, verdict='stopped', final=True, duration_s=1,
              message='the run was stopped', file=None, line=None))
    emit(dict(v=1, event='run-end', target='s3', verdict='stopped', report='r', restored=True,
              stopped=dict(reason='x', phase='test')))
    emit(dict(v=1, event='end', code=2))
    return 2


def fail():
    emit(dict(v=1, event='plan', cases=[dict(id=BROKEN, wired=True, attended=False, reasons=[])]))
    emit(dict(v=1, event='case-start', case=BROKEN, attempt=1))
    emit(dict(v=1, event='case-result', case=BROKEN, attempt=1, verdict='fail', final=True, duration_s=1.5,
              message='assert 3 == 0', file='host/test/hil/test_encoder.py', line=41))
    emit(dict(v=1, event='run-end', target='s3', verdict='error', report='r', restored=False, stopped=None))
    emit(dict(v=1, event='end', code=3))
    return 3


def run():
    path = option('--ids')
    ids = path and Path(path).read_text(encoding='utf-8').splitlines()
    log(ids=ids)
    wiring = None  # the ID of that question
    for line in (FOLDER / 'events.jsonl').read_text(encoding='utf-8').splitlines():
        event = json.loads(line)
        if event.get('kind') == 'wiring':
            wiring = event['id']
        if ids and BROKEN not in ids and wiring == event.get('id') and event['event'].startswith('question'):
            continue
        if ids and event['event'] == 'plan':
            event['cases'] = [case for case in event['cases'] if case['id'] in ids]
        if ids and event.get('case') and event['case'] not in ids:
            continue
        emit(event)
        if event['event'] == 'question':
            answer = json.loads(sys.stdin.readline())
            log(answer=answer)
            if answer.get('choice') == 'confirm':
                return fail()
        if ids == [BROKEN] and event['event'] == 'plan':
            emit(dict(v=1, event='end', code=2))
            return 2
        if ids and event['event'] == 'case-start' and event['case'] == HELD:
            return hold(ids)
    return 0


log(argv=[Path(argument).name if argument == option('--ids') else argument for argument in sys.argv[1:]])
if sys.argv[1] == 'list':
    show_list()
elif sys.argv[1] == 'run':
    sys.exit(run())
