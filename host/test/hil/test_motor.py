"""Motor controller HIL tests (mock, stall, and bare-board pins)."""
from __future__ import annotations

import argparse

import pytest

from bench import Vdev, as_endpoint
from hil._helpers import endpoint_for, no_motor_args
import motor_smoke


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-MOTOR-MOCK',))
def test_motor_mock(request, bench, evidence):
    endpoint = endpoint_for(request, bench)
    motor_smoke.run(
        bench.cli_path,
        endpoint,
        report=str(evidence.path('motor_mock.json')),
    )


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('vdev', 'bench'),
                 checklist=('HIL-MOTOR-STALL',))
def test_motor_mock_stall(bench, evidence):
    if bench.target == 'vdev':
        assert bench.vdev_path is not None
        with Vdev(bench.vdev_path, '--allow-crash') as proc:
            motor_smoke.run(
                bench.cli_path,
                proc.endpoint,
                report=str(evidence.path('motor_stall.json')),
                stall_ms=2000,
            )
        return

    assert bench.protocol_port is not None
    motor_smoke.run(
        bench.cli_path,
        as_endpoint(bench.protocol_port),
        report=str(evidence.path('motor_stall.json')),
        stall_ms=2000,
    )


@pytest.mark.hil(
    group='outputs',
    needs=('bare',),
    image='normal',
    drives=('pwm', 'dir', 'enc_a', 'enc_b'),
    checklist=('HIL-MOTOR-FUNCTION',),
    targets=('bench',),
)
def test_motor_real_no_motor(bench, evidence):
    assert bench.protocol_port is not None and bench.inventory is not None
    endpoint = as_endpoint(bench.protocol_port)
    args = no_motor_args(bench.inventory, evidence, 'motor_real_no_motor.json', cli=bench.cli_path, endpoint=endpoint)
    motor_smoke.run_real(bench.cli_path, endpoint, args)


@pytest.mark.hil(group='outputs', needs=('bare', 'mcpwm-pool'), image='normal', targets=('bench',),
                 pool=(14, 'mcpwm'), checklist=('HIL-MOTOR-POOL',))
def test_motor_pool(device, bench):
    args = argparse.Namespace(stack_wait=0.0)
    motor_smoke.pool_check(device, args, pins=bench.pool('mcpwm')[:14])
