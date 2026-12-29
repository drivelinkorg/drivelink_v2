"""Servo PWM HIL tests."""
from __future__ import annotations

import argparse

import pytest

from motor_smoke import VDEV_LOOP_HZ
import servo_smoke


@pytest.mark.hil(group='outputs', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-SERVO-VDEV',),
                 every_vdev=True)
def test_servo_vdev(bench, vdev, evidence):
    pwm_pin = bench.inventory.pin_for('servo')
    args = argparse.Namespace(
        cli=bench.cli_path,
        endpoint=vdev.endpoint,
        vdev=None,
        modules='vdev',
        no_servo=False,
        confirm_first_run=False,
        pwm_pin=pwm_pin,
        **bench.board.module_units('actuator.servo_pwm', {'pwm_pin': pwm_pin}),
        pwm_freq=50,
        min_us=1000,
        max_us=2000,
        loop_rate=VDEV_LOOP_HZ,
        pool_check='ledc-pool' in bench.board.capabilities,
        report=str(evidence.path('servo_vdev.json')),
        stack_wait=0.0,
    )
    servo_smoke.run(bench.cli_path, vdev.endpoint, args)


@pytest.mark.hil(
    group='outputs',
    needs=('bare',),
    image='normal',
    drives=('servo',),
    checklist=('S5-1-FUNCTION',),
    targets=('bench',),
)
def test_servo_real_no_servo(device, bench, evidence):
    pwm_pin = bench.inventory.pin_for('servo')
    args = argparse.Namespace(
        modules='real',
        no_servo=True,
        confirm_first_run=False,
        pwm_pin=pwm_pin,
        **bench.board.module_units('actuator.servo_pwm', {'pwm_pin': pwm_pin}),
        pwm_freq=50,
        min_us=1000,
        max_us=2000,
        loop_rate=1000,
        pool_check=False,
        report=str(evidence.path('servo_real_no_servo.json')),
        stack_wait=0.0,
    )
    servo_smoke.run(bench.cli_path, device.endpoint, args, cli=device)


@pytest.mark.hil(group='outputs', needs=('bare', 'ledc-pool'), image='normal', targets=('bench',),
                 pool=(9, 'ledc'), checklist=('S5-1-POOL',))
def test_servo_pool(device, bench):
    args = argparse.Namespace(loop_rate=1000, modules='real')
    servo_smoke.run_pool_check(device, args, pins=bench.pool('ledc')[:9])
