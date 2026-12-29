"""Motor controller HIL tests (mock, stall, and bare-board pins)."""
from __future__ import annotations

import argparse

import pytest

from bench import Vdev
from hil._helpers import no_motor_args
import motor_smoke


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-MOTOR-MOCK',), full_only=True)
def test_motor_mock(device, bench, evidence):
    motor_smoke.run(
        bench.cli_path,
        device.endpoint,
        report=str(evidence.path('motor_mock.json')),
        cli=device,
    )


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('vdev', 'bench'),
                 checklist=('HIL-MOTOR-STALL',))
def test_motor_mock_stall(request, bench, evidence):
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

    device = request.getfixturevalue('device')
    motor_smoke.run(
        bench.cli_path,
        device.endpoint,
        report=str(evidence.path('motor_stall.json')),
        stall_ms=bench.board.stall_ms,
        status_during_stall=bench.board.status_during_stall,
        cli=device,
    )


@pytest.mark.hil(
    group='outputs',
    needs=('bare',),
    image='normal',
    drives=('pwm', 'dir', 'enc_a', 'enc_b'),
    checklist=('HIL-MOTOR-FUNCTION',),
    targets=('vdev', 'bench'),
    every_vdev=True,
)
def test_motor_real_no_motor(device, bench, evidence, bare):
    args = no_motor_args(bench.board, bench.inventory, evidence, 'motor_real_no_motor.json')
    motor_smoke.run_real(bench.cli_path, device.endpoint, args, cli=device)


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('vdev',),
                 checklist=('HIL-MOTOR-VDEV',), every_vdev=True)
def test_motor_real_vdev(device, bench, evidence):
    """The real modules on vdev's simulated motor: polarity, velocity, position and the watchdog. It runs at
    vdev's loop rate, so with the gains of the mock motor, which hold there."""
    args = no_motor_args(bench.board, bench.inventory, evidence, 'motor_real_vdev.json', no_motor=False,
                         duty_cap=0.4, vel_kp=0.02, vel_ki=0.3, pos_kp=1.5, pos_ki=0.5)
    motor_smoke.run_real(bench.cli_path, device.endpoint, args, cli=device)


@pytest.mark.hil(group='outputs', needs=('bare', 'mcpwm-pool'), image='normal', targets=('vdev', 'bench'),
                 pool=(14, 'mcpwm'), checklist=('HIL-MOTOR-POOL',))
def test_motor_pool(device, bench):
    args = argparse.Namespace(stack_wait=0.0)
    motor_smoke.pool_check(device, args, pins=bench.pool('mcpwm')[:14])
