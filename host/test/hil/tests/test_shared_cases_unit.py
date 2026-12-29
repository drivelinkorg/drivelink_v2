"""What the shared cases give their smokes on each main board."""
from __future__ import annotations

from types import SimpleNamespace
from unittest.mock import Mock

import pytest

from bench.boards import ADAPTERS, adapter
from hil import test_capture, test_motor, test_ota, test_time

BOTH = pytest.mark.parametrize('kind', ADAPTERS)


def context(kind, folder):
    """The fixtures `bench`, `device` and `evidence` of a case, and the metrics it recorded."""
    metrics = {}
    return (SimpleNamespace(target='bench', cli_path='cli', board=adapter(kind)), SimpleNamespace(endpoint=None),
            SimpleNamespace(path=lambda name: folder / name, metric=metrics.__setitem__), metrics)


@BOTH
@pytest.mark.parametrize('long, seconds', ((False, 75), (True, 180)))
def test_the_clock_case_runs_75_s_and_180_s_with_long(monkeypatch, tmp_path, kind, long, seconds):
    asked = []
    monkeypatch.setattr(test_time.time_smoke, 'run', lambda args, cli: asked.append((args, cli)) or {'samples': 9})
    bench, device, evidence, metrics = context(kind, tmp_path)
    request = SimpleNamespace(config=SimpleNamespace(getoption={'--long': long}.__getitem__))
    for traffic in (False, True):
        test_time.test_time_sync(request, device, bench, evidence, traffic)
    assert [(args.duration, args.traffic, args.warmup_only, cli) for args, cli in asked] == [
        (seconds, False, False, device), (seconds, True, False, device)]
    assert metrics == {'time': {'samples': 9}}


@BOTH
def test_the_cases_take_the_limits_of_the_board(monkeypatch, tmp_path, kind):
    asked = []
    for module, name in ((test_capture.capture_smoke, 'run'), (test_motor.motor_smoke, 'run')):
        monkeypatch.setattr(module, name, lambda *_, **options: asked.append(options))
    bench, device, evidence, _ = context(kind, tmp_path)
    test_capture.test_capture_mock(device, bench)
    test_motor.test_motor_mock_stall(SimpleNamespace(getfixturevalue={'device': device}.__getitem__), bench, evidence)
    capture, stall = asked
    assert (capture['min_capture'], capture['cli']) == (bench.board.min_capture_bytes, device)
    assert (stall['stall_ms'], stall['status_during_stall'], stall['cli']) == (
        bench.board.stall_ms, bench.board.status_during_stall, device)


@BOTH
@pytest.mark.parametrize('failure', (False, True))
@pytest.mark.parametrize('pending', (False, True))
def test_no_case_runs_in_the_boot_that_confirmed_an_update(monkeypatch, tmp_path, kind, failure, pending):
    """hw_tests/D-60. A pending image stays: a reboot would roll it back before the runner has seen it."""
    asked, commands = [], []

    class Main:
        endpoint = None

        def __call__(self, op):
            commands.append(op)
            return {'pending_confirm': pending}

        def reboot(self, **options):
            commands.append('reboot')

    def campaign(*args, cli):
        asked.append((args, cli))
        if failure:
            raise AssertionError('the campaign failed')

    monkeypatch.setattr(test_ota.ota_smoke, 'run', campaign)
    bench, _, evidence, _ = context(kind, tmp_path)
    bench.ota_baseline, bench.ota_candidate = 'a.bin', 'b.bin'
    main = Main()
    if failure:
        with pytest.raises(AssertionError, match='the campaign failed'):
            test_ota.test_ota_bench(main, bench, evidence)
        # A board that no longer answers adds its error and doesn't replace the first one.
        silent = Mock(endpoint=None, side_effect=AssertionError('no answer'))
        with pytest.raises(AssertionError, match='the campaign failed') as caught:
            test_ota.test_ota_bench(silent, bench, evidence)
        assert getattr(caught.value, '__notes__', []) == (['Cleanup also failed: no answer'] if kind == 'h723' else [])
        asked.pop()
    else:
        test_ota.test_ota_bench(main, bench, evidence)
    assert asked == [(('cli', None, 'a.bin', 'b.bin'), main)]
    wanted = {'esp32s3': [], 'h723': ['ota-status'] if pending else ['ota-status', 'reboot']}
    assert commands == wanted[kind]
