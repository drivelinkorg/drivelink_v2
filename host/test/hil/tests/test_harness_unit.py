"""Offline unit tests for the pytest HIL harness (host/test/hil/conftest.py)."""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

HIL_DIR = Path(__file__).resolve().parents[1]
HOST_TEST_DIR = HIL_DIR.parent
REPO_ROOT = HIL_DIR.parents[2]
EXAMPLE_TOML = REPO_ROOT / 'docs' / 'bench.example.toml'

if str(HOST_TEST_DIR) not in sys.path:
    sys.path.insert(0, str(HOST_TEST_DIR))

from bench import BenchLock, Snapshot, auxes, confirm, load_inventory, read_bench
from bench.lock import LOCK_ENV, OWNER_ENV, recovery_path
from bench.tests.fakes import bench_text


def _ports(text: str) -> str:
    """A bench file whose S3 and fixture have fixed ports, so nothing looks for them by USB serial."""
    return (text.replace('usb_serial = "5A7B000001"', 'port = "COM99"')
            .replace('usb_serial = "4BDA4C051B115DBB"', 'port = "COM98"', 1))


def _write_temp_suite(tmp_path: Path, test_code: str, inventory_text: str | None = None) -> tuple[Path, Path]:
    suite = tmp_path / 'suite'
    suite.mkdir()
    (suite / 'conftest.py').write_text('from hil.conftest import *\n', encoding='utf-8')
    (suite / 'test_sample.py').write_text(test_code, encoding='utf-8')
    inv_path = tmp_path / 'bench.local.toml'
    inv_path.write_text(_ports(bench_text()) if inventory_text is None else inventory_text, encoding='utf-8')
    return suite, inv_path


def _run_pytest(suite: Path, *args: str) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    existing = env.get('PYTHONPATH', '')
    env[LOCK_ENV] = str(suite.with_name('bench.lock'))  # never the bench's own locks and confirmations
    env['PYTHONPATH'] = f'{HOST_TEST_DIR}{os.pathsep}{existing}' if existing else str(HOST_TEST_DIR)
    return subprocess.run(
        [sys.executable, '-m', 'pytest', '-c', str(HIL_DIR / 'pytest.ini'),
         '--rootdir', str(suite), '--confcutdir', str(suite), 'test_sample.py', *args],
        cwd=suite,
        env=env,
        capture_output=True,
        text=True,
        timeout=30,
    )


def test_missing_hil_marker_fails_collection(tmp_path: Path) -> None:
    suite, _ = _write_temp_suite(tmp_path, 'def test_unmarked():\n    pass\n')
    result = _run_pytest(suite, '--collect-only')
    assert result.returncode != 0
    assert 'missing @pytest.mark.hil' in (result.stdout + result.stderr), (result.stdout, result.stderr)


def test_unknown_hil_marker_argument_fails_collection(tmp_path: Path) -> None:
    suite, _ = _write_temp_suite(
        tmp_path,
        'import pytest\n@pytest.mark.hil(bogus=True)\ndef test_bad():\n    pass\n',
    )
    result = _run_pytest(suite, '--collect-only')
    assert result.returncode != 0
    assert 'unknown @pytest.mark.hil argument' in (result.stdout + result.stderr)


@pytest.mark.parametrize('arguments, message', (
    ('', "group=None is not one of core, safety,"),
    ("group='nightly'", "group='nightly' is not one of core, safety,"),
    ("group='everything'", "group='everything' is not one of core, safety,"),  # a selection, not a group
    ("group='core', attended=1", 'attended=1 is not True or False'),
    ("group='core', full_only='yes'", "full_only='yes' is not True or False"),
    ("group='core', generic=1", 'generic=1 is not True or False'),
    ("group='core', generic=True, image='bench'", 'only an unwired bench case of the normal image can be generic=True'),
    ("group='measured', generic=True, needs=('bare', 'fixture')", 'only an unwired bench case of the normal image'),
    ("group='core', every_vdev=True, targets=('bench',)", 'only a vdev case can be every_vdev=True'),
))
def test_a_marker_without_a_known_group_or_a_valid_flag_fails_collection(tmp_path: Path, arguments: str, message: str) -> None:
    suite, _ = _write_temp_suite(
        tmp_path, f'import pytest\n@pytest.mark.hil({arguments})\ndef test_bad():\n    pass\n')
    result = _run_pytest(suite, '--collect-only')
    assert result.returncode != 0
    assert message in (result.stdout + result.stderr), (result.stdout, result.stderr)


VDEV_CASES = """
import pytest

@pytest.mark.hil(group='core', targets=('vdev',))
def test_default(bench):
    assert bench.board.kind == 'esp32s3' and bench.pool('mcpwm')

@pytest.mark.hil(group='core', targets=('vdev', 'bench'), every_vdev=True)
def test_every(bench):
    assert bench.inventory.main.kind == bench.board.kind
    assert bench.inventory.pin_for('aux_sda') in bench.pool('gpio') or bench.board.kind == 'esp32s3'

@pytest.mark.hil(group='core', needs=('bare', 'shared-timers'), targets=('vdev',), every_vdev=True)
def test_timers(bench):
    assert bench.board.kind == 'h723'

@pytest.mark.hil(group='core', needs=('bare', 'mcpwm-pool'), targets=('vdev',))
def test_pool(bench):
    pass
"""


@pytest.mark.parametrize('board, passed, reasons', (
    (None, {'test_default', 'test_every', 'test_pool'}, ('esp32s3 has no shared-timers',)),
    ('h723', {'test_every', 'test_timers'}, ('vdev runs it as esp32s3 only (every_vdev)', 'h723 has no mcpwm-pool')),
))
def test_vdev_runs_the_cases_of_the_main_whose_profile_it_has(tmp_path: Path, board, passed, reasons) -> None:
    suite, _ = _write_temp_suite(tmp_path, VDEV_CASES)
    chosen = ('--vdev-board', board) if board else ()
    result = _run_pytest(suite, '--vdev', 'vdev', '--cli', 'cli', *chosen, '-v', '-rs')
    assert result.returncode == 0, (result.stdout, result.stderr)
    assert {line.split('::')[1].split()[0] for line in result.stdout.splitlines() if ' PASSED' in line} == passed
    assert all(reason in result.stdout for reason in reasons), result.stdout


def test_bench_defers_a_missing_tag_role_and_image(tmp_path: Path) -> None:
    code = """
import pytest

@pytest.mark.hil(group='core', needs=('bare', 'fixture'), image='normal', targets=('bench',))
def test_needs_fixture():
    pass

@pytest.mark.hil(group='core', needs=('bare',), image='hil-app', targets=('bench',))
def test_needs_hil_app():
    pass

@pytest.mark.hil(group='core', needs=('bare',), image='normal', drives=('pwm', 'enc_a'), targets=('bench',))
def test_needs_pins():
    pass
"""
    suite, inv_path = _write_temp_suite(tmp_path, code)
    evidence = tmp_path / 'evidence'
    result = _run_pytest(
        suite,
        '--target',
        'bench',
        '--inventory',
        str(inv_path),
        '--image',
        'normal',
        '--firmware',
        'generic',
        '--evidence',
        str(evidence),
        '-rs',
    )
    assert result.returncode in (0, 5), (result.stdout, result.stderr)
    assert 'HIL deferred tests' in result.stdout
    assert 'missing-tag: fixture' in result.stdout
    assert 'image: requires hil-app, active normal' in result.stdout
    assert 'missing-harness-role: enc_a' in result.stdout

    deferred_data = json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))
    # The runner's --firmware names the S3 image the active firmware was built on.
    assert (deferred_data['image'], deferred_data['firmware']) == ('normal', 'generic')
    assert len(deferred_data['deferred']) == 3
    by_name = {entry['nodeid'].split('::')[-1]: entry['reasons'] for entry in deferred_data['deferred']}
    assert by_name['test_needs_fixture'] == ['missing-tag: fixture']
    assert by_name['test_needs_hil_app'] == ['image: requires hil-app, active normal']
    assert by_name['test_needs_pins'] == ['missing-harness-role: enc_a']


WIRED_CASE = """
import pytest

@pytest.mark.hil(group='measured', needs=('bare', 'fixture'), targets=('bench',))
def test_measured():
    print('STARTED')
"""
NOT_CONFIRMED = [["harness 'fixture' is not confirmed: check its wires, then run `python tools/hil.py confirm fixture`"]]


def _confirm(monkeypatch: pytest.MonkeyPatch, inv_path: Path, *, hours_ago: float = 0) -> confirm.Confirmation:
    """The user's yes to the harness `fixture` of this bench file, in the lock folder that `_run_pytest` gives its child."""
    monkeypatch.setenv(LOCK_ENV, str(inv_path.with_name('bench.lock')))
    question = confirm.question(read_bench(inv_path), 'fixture')
    return confirm.confirm(inv_path, 'fixture', 'terminal', question['digest'],
                           datetime.now(timezone.utc) - timedelta(hours=hours_ago))


def _reasons(evidence: Path) -> list[list[str]]:
    return [row['reasons'] for row in json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))['deferred']]


@pytest.mark.parametrize('board', ('main', 'h723'))
@pytest.mark.parametrize('state', ('none', 'valid', 'expired', 'changed'))
def test_direct_pytest_starts_a_wired_case_only_with_a_valid_confirmation(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch, board: str, state: str) -> None:
    text = _ports(bench_text('fixture'))
    suite, inv_path = _write_temp_suite(tmp_path, WIRED_CASE, text)
    if state != 'none':
        _confirm(monkeypatch, inv_path, hours_ago=12 if state == 'expired' else 1)
    if state == 'changed':
        inv_path.write_text(text.replace('servo = 47\n', 'servo = 42\n'), encoding='utf-8')
    evidence = tmp_path / 'evidence'
    result = _run_pytest(suite, '--target', 'bench', '--board', board, '--inventory', str(inv_path), '--cli', 'fake-cli',
                         '--evidence', str(evidence), '-s')
    assert _reasons(evidence) == ([] if state == 'valid' else NOT_CONFIRMED), (result.stdout, result.stderr)
    if state == 'valid' and board == 'h723':  # it went on to look for the port of the board, which isn't there
        assert 'protocol_port = inventory.main.protocol.resolve()' in result.stdout, result.stdout
    else:
        assert ('STARTED' in result.stdout) == (state == 'valid'), result.stdout


def test_a_confirmation_that_ends_after_the_collection_stops_direct_pytest(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    suite, inv_path = _write_temp_suite(tmp_path, WIRED_CASE, _ports(bench_text('fixture')))
    _confirm(monkeypatch, inv_path)
    with (suite / 'conftest.py').open('a', encoding='utf-8') as stream:
        stream.write("\ndef pytest_runtestloop(session):\n    from bench.confirm import withdraw\n    withdraw('fixture')\n")
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--cli', 'fake-cli')
    assert result.returncode == 3, (result.stdout, result.stderr)
    assert NOT_CONFIRMED[0][0] in result.stdout + result.stderr


def test_the_fixture_opens_for_no_case_without_a_confirmation(tmp_path: Path) -> None:
    """Also not for a case that forgot to name it in `needs`."""
    code = WIRED_CASE.replace("('bare', 'fixture')", "('bare',)").replace('test_measured()', 'test_measured(fixture)')
    suite, inv_path = _write_temp_suite(tmp_path, code, _ports(bench_text('fixture')))
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--cli', 'fake-cli', '-s')
    assert result.returncode == 1, (result.stdout, result.stderr)
    assert NOT_CONFIRMED[0][0] in result.stdout
    assert 'STARTED' not in result.stdout


def test_missing_fixture_roles_fail_a_confirmed_case(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    inventory = _ports(bench_text('fixture')).replace(
        'fixture_roles = { pwm = 39, dir = 40, servo = 16, enc_a = 17, enc_b = 18 }', '')
    suite, inv_path = _write_temp_suite(tmp_path, WIRED_CASE.replace('test_measured()', 'test_measured(fixture)'), inventory)
    _confirm(monkeypatch, inv_path)
    evidence = tmp_path / 'evidence'
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--cli', 'fake-cli',
                         '--evidence', str(evidence))
    assert result.returncode != 0
    assert 'missing fixture_roles of main in the wired harness' in result.stdout + result.stderr
    assert _reasons(evidence) == []


@pytest.mark.parametrize('board', ('main', 'h723'))
@pytest.mark.parametrize('copy', ('none', 'of the run', 'of an expired one', 'of another harness', 'of another wiring', 'broken'))
def test_under_the_runner_only_its_copy_of_the_confirmation_counts(
        tmp_path: Path, monkeypatch: pytest.MonkeyPatch, board: str, copy: str) -> None:
    suite, inv_path = _write_temp_suite(tmp_path, WIRED_CASE, _ports(bench_text('fixture')))
    record = _confirm(monkeypatch, inv_path, hours_ago=13 if 'expired' in copy else 0).to_dict()  # stored too
    evidence, snapshot, file = (tmp_path / name for name in ('evidence', 'snapshot.json', 'confirmation.json'))
    record |= {'of another harness': dict(harness='a'), 'of another wiring': dict(digest='0' * 64)}.get(copy, {})
    file.write_text('{' if copy == 'broken' else json.dumps(record), encoding='utf-8')
    loaded = load_inventory(inv_path, board)
    kind = loaded.main.kind
    assert loaded.has_tag('fixture')
    snapshot.write_text(json.dumps(Snapshot(loaded.main.device_id, [], [], []).to_json()), encoding='utf-8')
    with BenchLock(tmp_path / 'mine.lock') as lock:
        monkeypatch.setenv(OWNER_ENV, lock.info.token)
        recovery_path(lock.path, kind).write_text(json.dumps(dict(
            run=str(tmp_path), inventory_sha=loaded.sha256, slot=0, kind=kind, board=board,
            device_id=loaded.main.device_id)), encoding='utf-8')
        result = _run_pytest(
            suite, '--target', 'bench', '--board', board, '--inventory', str(inv_path), '--lock-held',
            '--lock-path', str(lock.path), '--inventory-sha', loaded.sha256, '--run-snapshot', str(snapshot),
            '--image-sha', 'a' * 64, '--image-slot', '0', '--cli', 'fake-cli', '--evidence', str(evidence),
            *(() if copy == 'none' else ('--confirmation', str(file))))
    shown = result.stdout + result.stderr
    if copy in ('none', 'of the run', 'of an expired one'):
        assert _reasons(evidence) == (NOT_CONFIRMED if copy == 'none' else []), shown
        assert (result.returncode == 0) == (copy == 'none'), shown  # else it went on to the board, which isn't there
    else:
        assert result.returncode == 4, shown
        assert copy == 'broken' or f'is not for the wiring of {board}' in shown


PAIR_CASE = """
import pytest

@pytest.mark.hil(group='aux', auxes=('f411',), targets=('bench',), checklist=('X',))
def test_pair(aux):
    pass
"""
PAIR = 'h723+f411:spi'


@pytest.mark.parametrize('wrong', ('', 'token', 'run', 'device_id', 'bus', 'pair'))
def test_a_pair_needs_the_lock_and_the_record_of_this_run(tmp_path: Path, monkeypatch: pytest.MonkeyPatch, wrong: str) -> None:
    suite, inv_path = _write_temp_suite(tmp_path, PAIR_CASE)
    loaded, evidence, snapshot = load_inventory(inv_path, 'h723'), tmp_path / 'evidence', tmp_path / 'snapshot.json'
    aux = loaded.aux_of('f411')
    snapshot.write_text(json.dumps(Snapshot(loaded.main.device_id, [], [], []).to_json()), encoding='utf-8')
    image = auxes.AuxImage(name='spi', transport='i2c' if wrong == 'bus' else 'spi', i2c_hz=None, version='0.3.2',
                           build_id='01234567', elf_sha='ab' * 32, app_bytes=1, files=())
    record = dict(run=str(tmp_path), board=aux.name, device_id=aux.device_id, image=image.to_record())
    record |= {wrong: 'another'} if wrong in record else {}
    with BenchLock(tmp_path / 'mine.lock') as lock:
        with BenchLock(tmp_path / 'f411.lock', token='another' if wrong == 'token' else lock.info.token) as aux_lock:
            monkeypatch.setenv(OWNER_ENV, lock.info.token)
            monkeypatch.setenv('DRIVELINK_F411_BENCH_LOCK', str(aux_lock.path))
            recovery_path(aux_lock.path, 'f411').write_text(json.dumps(record), encoding='utf-8')
            recovery_path(lock.path, 'h723').write_text(json.dumps(dict(
                run=str(tmp_path), inventory_sha=loaded.sha256, slot=0, kind='h723', board='h723',
                device_id=loaded.main.device_id)), encoding='utf-8')
            result = _run_pytest(
                suite, '--target', 'bench', '--board', 'h723', '--inventory', str(inv_path), '--lock-held',
                '--lock-path', str(lock.path), '--inventory-sha', loaded.sha256, '--run-snapshot', str(snapshot),
                '--image-sha', 'a' * 64, '--image-slot', '0', '--cli', 'fake-cli', '--evidence', str(evidence),
                '--pair', 'h723+s3-aux:i2c' if wrong == 'pair' else PAIR)
    shown = result.stdout + result.stderr
    if wrong:
        assert result.returncode == 4, shown
    else:
        assert result.returncode not in (0, 4), shown  # it was not skipped, and went on to the board, which isn't there
        assert 'runs on a pair' not in shown
    if wrong in ('run', 'device_id', 'bus'):
        assert 'the recovery record of the f411 does not match this session' in shown


def test_a_pair_runs_under_the_runner_alone(tmp_path: Path) -> None:
    suite, inv_path = _write_temp_suite(tmp_path, PAIR_CASE)
    result = _run_pytest(suite, '--target', 'bench', '--board', 'h723', '--inventory', str(inv_path), '--pair', PAIR)
    assert result.returncode == 4
    assert f'python tools/hil.py run {PAIR} aux' in result.stdout + result.stderr


@pytest.mark.parametrize('session, passes', ((2, True), (1, False)))
def test_the_boot_case_needs_a_new_boot(session: int, passes: bool) -> None:
    from hil.test_pairs import test_aux_boots_its_image as case

    boots = [dict(session=number, handoff=dict(requested=False, installed=False, sha_us=31000)) for number in (1, session)]
    aux = SimpleNamespace(boot=lambda: boots.pop(0), reset=lambda: None)
    evidence = SimpleNamespace(metric=lambda *_: None)
    if passes:
        case(aux, evidence)
    else:
        with pytest.raises(AssertionError, match='boot before the reset'):
            case(aux, evidence)


def test_the_runners_confirmation_needs_the_runners_lock(tmp_path: Path) -> None:
    suite, inv_path = _write_temp_suite(tmp_path, WIRED_CASE, _ports(bench_text('fixture')))
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--confirmation', 'file.json')
    assert result.returncode == 4
    assert '--confirmation is an option of tools/hil.py' in result.stdout + result.stderr
    assert _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--confirm-pins').returncode == 4


def test_direct_pytest_drives_only_loose_pins(tmp_path: Path) -> None:
    code = """
import pytest

@pytest.mark.hil(group='core', drives=('pwm',), targets=('bench',))
def test_loose():
    pass

@pytest.mark.hil(group='core', drives=('servo',), targets=('bench',))
def test_on_the_harness():
    pass

@pytest.mark.hil(group='core', drives=('enc_a',), targets=('bench',))
def test_not_declared():
    pass

@pytest.mark.hil(group='core', needs=('bare', 'ledc-pool'), pool=(8, 'ledc'), targets=('bench',))
def test_pool():
    pass
"""
    text = _ports(bench_text('fixture')).replace('servo = 47\n', 'servo = 39\nenc_a = 4\n')
    suite, inv_path = _write_temp_suite(tmp_path, code, text)
    evidence = tmp_path / 'evidence'
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--cli', 'fake-cli',
                         '--evidence', str(evidence))
    wired = "wired-pin: GPIO39 of main on the wired harness 'fixture'"
    found = _reasons(evidence)
    assert found[:2] == [[wired], ['gpio-not-declared-unconnected: enc_a']]  # test_loose runs
    assert len(found) == 3, result.stdout
    assert found[2][0] == 'needs 8 eligible unconnected GPIOs for pool check'


def test_allow_powered_refused_without_tty(tmp_path: Path) -> None:
    suite, inv_path = _write_temp_suite(
        tmp_path,
        'import pytest\n@pytest.mark.hil(group="core")\ndef test_ok():\n    pass\n',
    )
    result = _run_pytest(
        suite,
        '--target',
        'bench',
        '--inventory',
        str(inv_path),
        '--allow-powered',
    )
    assert result.returncode != 0
    assert '--allow-powered requires an interactive terminal' in (result.stdout + result.stderr)


def test_powered_inventory_refused_without_allow_powered(tmp_path: Path) -> None:
    powered = EXAMPLE_TOML.read_text(encoding='utf-8').replace('driver_supply = false', 'driver_supply = true')
    suite, inv_path = _write_temp_suite(
        tmp_path,
        'import pytest\n@pytest.mark.hil(group="core")\ndef test_ok():\n    pass\n',
        inventory_text=powered,
    )
    result = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path))
    assert result.returncode != 0
    assert 'driver_supply=true or motor=true' in (result.stdout + result.stderr)


def test_active_bench_lock_aborts_before_touching_board(tmp_path: Path) -> None:
    suite, inv_path = _write_temp_suite(
        tmp_path,
        """
import pytest

@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('bench',))
def test_uses_bench(bench):
    raise AssertionError('should not run when lock is held')
""",
    )
    lock_path = tmp_path / 'bench.lock'
    with BenchLock(lock_path, command='other-holder'):
        result = _run_pytest(
            suite,
            '--target',
            'bench',
            '--inventory',
            str(inv_path),
            '--cli',
            'fake-cli',
            '--lock-path',
            str(lock_path),
        )
    assert result.returncode != 0
    assert 'other-holder' in (result.stdout + result.stderr), (result.stdout, result.stderr)
    assert 'should not run when lock is held' not in (result.stdout + result.stderr)


def _deferred(tmp_path: Path, inventory: str, module: str, *options: str) -> list[dict]:
    """The cases `module` defers on the bench of `inventory` with the normal image."""
    inv_path = tmp_path / 'bench.local.toml'
    inv_path.write_text(inventory, encoding='utf-8')
    evidence = tmp_path / 'evidence'
    result = subprocess.run(
        [sys.executable, '-m', 'pytest', '-c', str(HIL_DIR / 'pytest.ini'), str(HIL_DIR / module), '--target', 'bench',
         *options, '--inventory', str(inv_path), '--image', 'normal', '--evidence', str(evidence), '-rs'],
        env={**os.environ, LOCK_ENV: str(tmp_path / 'bench.lock')}, capture_output=True, text=True, timeout=30)
    assert result.returncode in (0, 5), (result.stdout, result.stderr)
    return json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))['deferred']


def test_uart_comm_collects_all_22_tests_under_hil_app(tmp_path: Path) -> None:
    inventory = EXAMPLE_TOML.read_text(encoding='utf-8').replace('usb_serial = "5A7B000001"', 'port = "COM99"')
    deferred = _deferred(tmp_path, inventory, 'test_uart_comm.py')
    assert len(deferred) == 22
    assert all(entry['image'] == 'hil-app' for entry in deferred)


def test_h723_fixture_cases_defer_without_fixture_tag(tmp_path: Path) -> None:
    deferred = _deferred(tmp_path, _ports(bench_text()), 'test_h723_fixture.py', '--board', 'h723')
    assert len(deferred) == 9
    assert all('missing-tag: fixture' in entry['reasons'] for entry in deferred)


def test_the_h723_device_carries_the_inventory_of_the_run_into_the_recovery_hint() -> None:
    from hil.conftest import bench_device

    inventory = load_inventory(EXAMPLE_TOML, 'h723')
    device = bench_device(SimpleNamespace(cli_path='cli', inventory=inventory, protocol_port='COM99'))
    assert device.restore_target() == ['--main', 'h723', '--inventory', str(EXAMPLE_TOML), '--board', 'h723']
    s3 = bench_device(SimpleNamespace(cli_path='cli', inventory=load_inventory(EXAMPLE_TOML), protocol_port='COM99'))
    assert s3.restore_target() == ['--endpoint', 'serial://COM99']
