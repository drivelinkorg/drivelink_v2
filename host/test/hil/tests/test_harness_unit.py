"""Offline unit tests for the pytest HIL harness (host/test/hil/conftest.py)."""
from __future__ import annotations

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

from bench import BenchLock, Snapshot, load_inventory
from bench.lock import OWNER_ENV, recovery_path


def _write_temp_suite(tmp_path: Path, test_code: str, inventory_text: str | None = None) -> tuple[Path, Path]:
    suite = tmp_path / 'suite'
    suite.mkdir()
    (suite / 'conftest.py').write_text('from hil.conftest import *\n', encoding='utf-8')
    (suite / 'test_sample.py').write_text(test_code, encoding='utf-8')
    inv_path = tmp_path / 'bench.local.toml'
    if inventory_text is None:
        raw = EXAMPLE_TOML.read_text(encoding='utf-8')
        raw = raw.replace('usb_serial = "5A7B000001"', 'port = "COM99"')
        raw = raw.replace('usb_serial = "4BDA4C051B115DBB"', 'port = "COM98"')
        inv_path.write_text(raw, encoding='utf-8')
    else:
        inv_path.write_text(inventory_text, encoding='utf-8')
    return suite, inv_path


def _run_pytest(suite: Path, *args: str) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    existing = env.get('PYTHONPATH', '')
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


def test_bench_defers_missing_tag_image_mismatch_and_unapproved_pins(tmp_path: Path) -> None:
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
    assert 'pin-approval-required' in result.stdout

    deferred_data = json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))
    # The runner's --firmware names the S3 image the active firmware was built on.
    assert (deferred_data['image'], deferred_data['firmware']) == ('normal', 'generic')
    assert len(deferred_data['deferred']) == 3
    by_name = {entry['nodeid'].split('::')[-1]: entry['reasons'] for entry in deferred_data['deferred']}
    assert by_name['test_needs_fixture'] == ['missing-tag: fixture']
    assert by_name['test_needs_hil_app'] == ['image: requires hil-app, active normal']
    assert 'missing-harness-role: enc_a' in by_name['test_needs_pins']
    assert 'pin-approval-required: pass --confirm-pins after verifying bare board' in by_name['test_needs_pins']


def test_fixture_tag_requires_confirm_pins_or_runner_lock_and_never_defers_missing_roles(tmp_path: Path) -> None:
    code = """
import pytest

@pytest.mark.hil(group='core', needs=('bare', 'fixture'), targets=('bench',))
def test_fixture_signal(fixture):
    pass
"""
    inventory = (EXAMPLE_TOML.read_text(encoding='utf-8')
                 .replace('usb_serial = "5A7B000001"', 'port = "COM99"')
                 .replace('usb_serial = "4BDA4C051B115DBB"', 'port = "COM98"')
                 .replace('tags = ["bare", "aux-pair"]', 'tags = ["bare", "fixture"]'))
    suite, inv_path = _write_temp_suite(tmp_path, code, inventory)

    # Without --confirm-pins, direct pytest defers for pin approval.
    ev1 = tmp_path / 'ev1'
    res1 = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path), '--evidence', str(ev1))
    assert res1.returncode in (0, 5), (res1.stdout, res1.stderr)
    by_case = json.loads((ev1 / 'deferred.json').read_text(encoding='utf-8'))['deferred']
    assert [(row['nodeid'], row['reasons']) for row in by_case] == [
        ('test_sample.py::test_fixture_signal', ['pin-approval-required: pass --confirm-pins after verifying wired fixture'])
    ]

    # With --confirm-pins, missing fixture_roles fails as a setup error rather than deferring.
    ev2 = tmp_path / 'ev2'
    res2 = _run_pytest(suite, '--target', 'bench', '--inventory', str(inv_path),
                       '--confirm-pins', '--cli', 'fake-cli',
                       '--lock-path', str(tmp_path / 'bench.lock'),
                       '--evidence', str(ev2))
    assert res2.returncode != 0
    assert 'missing Harness v1 fixture_roles' in (res2.stdout + res2.stderr)
    assert json.loads((ev2 / 'deferred.json').read_text(encoding='utf-8'))['deferred'] == []


@pytest.mark.parametrize('board', ('main', 'h723'))
def test_a_wired_case_needs_confirm_pins_under_the_runner_too(tmp_path: Path, board: str) -> None:
    inventory = (EXAMPLE_TOML.read_text(encoding='utf-8')
                 .replace('usb_serial = "5A7B000001"', 'port = "COM99"')
                 .replace('usb_serial = "4BDA4C051B115DBB"', 'port = "COM98"')
                 .replace('tags = ["bare", "aux-pair"]', 'tags = ["bare", "fixture"]')
                 .replace('tags = ["bare"]', 'tags = ["bare", "fixture"]')
                 .replace('# [boards.h723.fixture]\n# reset_target = 2\n# led = 26\n',
                          '[boards.h723.fixture]\nreset_target = 2\nled = 26\n'))
    suite, inv_path = _write_temp_suite(tmp_path, """
import pytest

@pytest.mark.hil(group='measured', needs=('bare', 'fixture'), targets=('bench',))
def test_measured():
    pass
""", inventory)
    evidence, snapshot = tmp_path / 'evidence', tmp_path / 'snapshot.json'
    loaded = load_inventory(inv_path, board)
    kind = loaded.main.kind
    assert loaded.has_tag('fixture')
    snapshot.write_text(json.dumps(Snapshot(loaded.main.device_id, [], [], []).to_json()), encoding='utf-8')
    with BenchLock(tmp_path / 'mine.lock') as lock, pytest.MonkeyPatch.context() as env:
        env.setenv(OWNER_ENV, lock.info.token)
        recovery_path(lock.path, kind).write_text(json.dumps(dict(
            run=str(tmp_path), inventory_sha=loaded.sha256, slot=0, kind=kind, board=board,
            device_id=loaded.main.device_id)), encoding='utf-8')
        result = _run_pytest(
            suite, '--target', 'bench', '--board', board, '--inventory', str(inv_path), '--lock-held',
            '--lock-path', str(lock.path), '--inventory-sha', loaded.sha256, '--run-snapshot', str(snapshot),
            '--image-sha', 'a' * 64, '--image-slot', '0', '--cli', 'fake-cli', '--evidence', str(evidence))
    assert result.returncode in (0, 5), (result.stdout, result.stderr)
    deferred = json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))['deferred']
    assert [row['reasons'] for row in deferred] == [
        ['pin-approval-required: pass --confirm-pins after verifying wired fixture']]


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
        capture_output=True, text=True, timeout=30)
    assert result.returncode in (0, 5), (result.stdout, result.stderr)
    return json.loads((evidence / 'deferred.json').read_text(encoding='utf-8'))['deferred']


def test_uart_comm_collects_all_22_tests_under_hil_app(tmp_path: Path) -> None:
    inventory = EXAMPLE_TOML.read_text(encoding='utf-8').replace('usb_serial = "5A7B000001"', 'port = "COM99"')
    deferred = _deferred(tmp_path, inventory, 'test_uart_comm.py')
    assert len(deferred) == 22
    assert all(entry['image'] == 'hil-app' for entry in deferred)


def test_h723_fixture_cases_defer_without_fixture_tag(tmp_path: Path) -> None:
    inventory = EXAMPLE_TOML.read_text(encoding='utf-8').replace('usb_serial = "4BDA4C051B115DBB"', 'port = "COM98"')
    deferred = _deferred(tmp_path, inventory, 'test_h723_fixture.py', '--board', 'h723')
    assert len(deferred) == 9
    assert all('missing-tag: fixture' in entry['reasons'] for entry in deferred)


def test_the_h723_device_carries_the_inventory_of_the_run_into_the_recovery_hint() -> None:
    from hil.conftest import bench_device

    inventory = load_inventory(EXAMPLE_TOML, 'h723')
    device = bench_device(SimpleNamespace(cli_path='cli', inventory=inventory, protocol_port='COM99'))
    assert device.restore_target() == ['--main', 'h723', '--inventory', str(EXAMPLE_TOML), '--board', 'h723']
    s3 = bench_device(SimpleNamespace(cli_path='cli', inventory=load_inventory(EXAMPLE_TOML), protocol_port='COM99'))
    assert s3.restore_target() == ['--endpoint', 'serial://COM99']
