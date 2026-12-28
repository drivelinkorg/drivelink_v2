"""Core, protocol, safety, and source HIL tests."""
from __future__ import annotations

import pytest

import hardware_smoke
from hil._helpers import endpoint_for, run_uart_comm_script


def run_smoke(bench, script, *args):
    """A raw smoke of the main firmware, told which board to expect."""
    assert bench.protocol_port is not None
    run_uart_comm_script(script, '--port', bench.protocol_port, *bench.board.raw_args(), *args)


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CORE-SMOKE',))
def test_hardware_smoke(request, bench, evidence):
    endpoint = endpoint_for(request, bench)
    hardware_smoke.run(bench.cli_path, endpoint, report=str(evidence.path('hardware_smoke.json')))


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-PROTOCOL',))
def test_smoke_protocol_firmware(bench):
    assert bench.protocol_port is not None
    run_uart_comm_script('smoke_protocol_firmware.py', '--port', bench.protocol_port,
                         '--baud', str(bench.board.raw_baud))


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-CORE-LAYOUT',))
def test_smoke_core_firmware(bench):
    run_smoke(bench, 'smoke_core_firmware.py')


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-SAFE-MODE',))
def test_smoke_core_safe_mode(bench):
    run_smoke(bench, 'smoke_core_firmware.py', '--safe-mode')


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-SAFETY',))
def test_smoke_safety_firmware(bench):
    run_smoke(bench, 'smoke_safety_firmware.py')


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-SAFETY-BENCH',))
def test_smoke_safety_bench(bench):
    run_smoke(bench, 'smoke_safety_firmware.py', '--bench')


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-WATCHDOG',))
def test_smoke_safety_wdt(bench):
    run_smoke(bench, 'smoke_safety_firmware.py', '--bench', '--wdt')


@pytest.mark.hil(group='clock', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-SOURCES',))
def test_smoke_sources_firmware(bench, evidence):
    run_smoke(bench, 'smoke_sources_firmware.py', '--report', str(evidence.path('smoke_sources.json')))
