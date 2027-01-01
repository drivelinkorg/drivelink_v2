"""The markers of the real cases against the adapters and the coverage ledger, without a board."""
from __future__ import annotations

import io
import json
from pathlib import Path
import subprocess
import sys
import tokenize

import pytest

from bench.boards import ADAPTERS, Board, exclusion
from bench.groups import GROUPS
from bench.ledger import load_ledger, problems

HIL_DIR = Path(__file__).resolve().parents[1]
# Files for one board. CAPABILITY_FILES hold only cases about something that no other main has: the USB link
# and timers with several channels. The fixture cases merge with their S3 twins in phase T14 of hw_tests; the
# ledger's gaps name them.
CAPABILITY_FILES = {'test_h723.py', 'test_h723_pins.py'}
BOARD_FILES = CAPABILITY_FILES | {'test_h723_fixture.py', 'test_h723_recovery.py'}


class ThirdMain(Board):
    """A made-up main without any special capability."""
    kind = 'third'
    images = {'normal': None, 'bench': None}


@pytest.fixture(scope='module')
def cases(tmp_path_factory):
    path = tmp_path_factory.mktemp('collected') / 'cases.json'
    result = subprocess.run(
        [sys.executable, '-m', 'pytest', '-c', str(HIL_DIR / 'pytest.ini'), str(HIL_DIR),
         f'--ignore={HIL_DIR / "tests"}', '--collect-only', '-q', '--hil-collect', str(path)],
        capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, (result.stdout, result.stderr)
    return json.loads(path.read_text(encoding='utf-8'))


def test_the_ledger_matches_the_cases(cases):
    found = problems(load_ledger(), cases, ADAPTERS)
    assert not found, '\n'.join([*found, 'python tools/hil.py ledger --write updates the counts'])


def test_every_group_has_cases_and_the_wired_cases_have_their_own(cases):
    assert {case['group'] for case in cases} == set(GROUPS)
    assert {case['group'] for case in cases if 'fixture' in case['needs']} == {'measured', 'recovery'}
    assert all('fixture' in case['needs'] for case in cases if case['group'] in ('measured', 'recovery'))
    assert not [case['nodeid'] for case in cases if case['attended']]


def test_the_line_of_a_case_is_where_it_begins(cases):
    for case in cases:
        path, _, name = case['nodeid'].partition('::')
        lines = (HIL_DIR / path).read_text(encoding='utf-8').splitlines()[case['line'] - 1:]
        assert lines[0].lstrip().startswith(('@', 'def ')), case['nodeid']  # its first decorator, if it has one
        if path != 'test_uart_comm.py':  # which makes its cases in a loop
            assert next(line for line in lines if line.startswith('def ')).startswith(f"def {name.partition('[')[0]}(")


def test_a_new_main_gets_every_shared_case(cases):
    bench = [case for case in cases if 'bench' in case['targets']]
    shared = {case['nodeid'] for case in bench if not case['capabilities']}
    assert {case['nodeid'] for case in bench if exclusion(ThirdMain(), case, load_ledger()) is None} == shared
    # A real main leaves a case out for a capability or a gap, never because an image is missing.
    for board in ADAPTERS.values():
        reasons = {exclusion(board, case, load_ledger()) for case in bench} - {None}
        assert not [reason for reason in reasons if 'has no image' in reason]


def test_a_file_for_one_board_holds_only_cases_about_its_capabilities(cases):
    found = [case for case in cases
             if 'bench' in case['targets'] and case['nodeid'].split('::')[0] in CAPABILITY_FILES]
    assert {case['nodeid'].split('::')[0] for case in found} == CAPABILITY_FILES
    assert all(case['capabilities'] for case in found)


def board_names(source):
    """The lines of `source` that name a board kind outside a comment."""
    kinds = (tokenize.NAME, tokenize.STRING, getattr(tokenize, 'FSTRING_MIDDLE', None))
    return [f'{token.start[0]}: {token.string}' for token in tokenize.generate_tokens(io.StringIO(source).readline)
            if token.type in kinds and any(kind in token.string.lower() for kind in ADAPTERS)]


def test_shared_case_files_name_no_board_kind():
    assert board_names("a = 'h723'\nb = f'esp32s3 {a}'\nh723_c = 1  # h723\n") == [
        "1: 'h723'", board_names("\nb = f'esp32s3 {a}'\n")[0], '3: h723_c']
    named = []
    for path in sorted(HIL_DIR.glob('test_*.py')):
        if path.name in BOARD_FILES:
            continue
        named += [f'{path.name}:{line}' for line in board_names(path.read_text(encoding='utf-8'))]
    assert not named, named


@pytest.mark.parametrize('needs, message', (
    ("('bare', 'three-cores')", 'names no equipment tag or board capability: three-cores'),
    ("('bare', 'fixture', 'usb-link'), drives=('pwm',)", 'a case that drives pins of the h723 may need no equipment'),
    ("('bare', 'two-cores'), pool=(1, (4, 5))", 'expected (number of pins, pool name)'),
    ("('bare', 'two-cores'), pool=(1, 'dac')", "esp32s3 has no pool (1, 'dac')"),
    ("('bare',), auxes=('f405',)", "auxes=('f405',) names an aux of no pair"),
    ("('bare',), auxes=('f411',)", 'a case with auxes is a bench case of the group aux'),
))
def test_a_marker_the_boards_cannot_meet_fails_collection(tmp_path, needs, message):
    from hil.tests.test_harness_unit import _run_pytest, _write_temp_suite

    suite, _ = _write_temp_suite(
        tmp_path, f"import pytest\n@pytest.mark.hil(group='core', needs={needs}, targets=('bench',))\ndef test_bad():\n    pass\n")
    result = _run_pytest(suite, '--collect-only')
    assert result.returncode != 0
    assert message in result.stdout + result.stderr, (result.stdout, result.stderr)
