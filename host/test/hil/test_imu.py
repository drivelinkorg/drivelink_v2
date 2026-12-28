"""IMU HIL tests."""
from __future__ import annotations

import pytest

import imu_smoke


@pytest.mark.parametrize('model', ('bno055', 'mpu6050'))
@pytest.mark.hil(
    group='buses',
    needs=('bare',),
    image='normal',
    drives=('imu_sda', 'imu_scl'),
    checklist=('HIL-IMU-MISSING',),
    targets=('bench',),
)
def test_imu_missing_sensor(device, bench, model):
    # Each model fails cleanly with nothing on the bus: bno055 at InitFailed
    # stage 2 or 3, mpu6050 at stage 5 (imu_i2c I3).
    imu_smoke.run(
        bench.cli_path,
        device.endpoint,
        modules='real',
        missing_sensor=True,
        sda=bench.inventory.pin_for('imu_sda'),
        scl=bench.inventory.pin_for('imu_scl'),
        model=model,
        cli=device,
    )
