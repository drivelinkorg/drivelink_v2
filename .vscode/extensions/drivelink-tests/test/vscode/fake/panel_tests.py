"""Fake software adapter for the VS Code integration suite."""

import argparse
import json
from pathlib import Path
import sys

parser = argparse.ArgumentParser()
parser.add_argument('action')
parser.add_argument('source')
parser.add_argument('--ids', type=Path)
options = parser.parse_args()
if options.source == 'vdev':
    sys.exit('Configure the host build for vdev')
if options.action == 'list':
    for case in ('pass', 'fail', 'waiting'):
        print(json.dumps(dict(event='case', id=f'suite|{case}', label=case, suite='suite', file='tools/panel_tests.py', line=6)))
else:
    for identifier in options.ids.read_text(encoding='utf-8').splitlines():
        case = identifier.split('|')[1]
        if case == 'waiting':
            Path('tools/software-started').touch()
            sys.stdin.read()
            Path('tools/software-stopped').touch()
            break
        state = 'failed' if case == 'fail' else 'passed'
        print(json.dumps(dict(event='result', id=identifier, state=state, message='bad value',
                              file='tools/panel_tests.py', line=10)), flush=True)
    print(json.dumps(dict(event='output', text='software run log\n')), flush=True)
