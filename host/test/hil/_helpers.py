"""Shared helpers for HIL pytest test modules."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys

import pytest

from bench import as_endpoint

REPO_ROOT = Path(__file__).resolve().parents[3]
UART_COMM_DIR = REPO_ROOT / 'firmware' / 'test' / 'uart_comm'


def endpoint_for(request: pytest.FixtureRequest, bench) -> str:
    if bench.target == 'vdev':
        return request.getfixturevalue('vdev').endpoint
    assert bench.protocol_port is not None
    return as_endpoint(bench.protocol_port)


def run_uart_comm_script(script_name: str, *args: str, timeout: int = 120) -> subprocess.CompletedProcess[str]:
    script = UART_COMM_DIR / script_name
    result = subprocess.run(
        [sys.executable, str(script), *args],
        cwd=str(UART_COMM_DIR),
        capture_output=True,
        encoding='utf-8',
        timeout=timeout,
    )
    print(result.stdout, end='')
    if result.stderr:
        print(result.stderr, end='', file=sys.stderr)
    assert result.returncode == 0, (script_name, result.returncode, result.stdout, result.stderr)
    return result


def no_motor_args(board, inventory, evidence, report: str, **more) -> argparse.Namespace:
    """motor_smoke.run_real()'s arguments for the no-motor run on the inventory's motor pins, with the
    units that serve them on `board`. `more` adds to them or replaces some."""
    pins = {arg: inventory.pin_for(role) for arg, role in (
        ('pwm_pin', 'pwm'), ('dir_pin', 'dir'), ('enc_a', 'enc_a'), ('enc_b', 'enc_b'))}
    units = {'pwm_unit': board.module_units('actuator.pwm_dir', pins)['unit'],
             'quad_unit': board.module_units('feedback.quadrature', {'pin_a': pins['enc_a'],
                                                                     'pin_b': pins['enc_b']})['unit']}
    args = dict(
        modules='real', no_motor=True, pool_check=False, freq_check=False, pwm_freq=None, glitch_ns=None,
        confirm_first_run=False, **pins, **units, cpr=1440.0, gear=1.0, invert_motor=False, invert_encoder=False,
        no_pullup=False, duty_cap=0.2, probe_duty=0.1, velocity_limit=4.0, vel_kp=0.02, vel_ki=0.1, pos_kp=2.0,
        pos_ki=0.0, velocity_target=2.0, velocity_tolerance=0.5, position_step=1.0, position_tolerance=0.15,
        loop_rate=None, stall=False, stall_ms=2000, stack_wait=0.0, report=str(evidence.path(report)))
    return argparse.Namespace(**args | more)
