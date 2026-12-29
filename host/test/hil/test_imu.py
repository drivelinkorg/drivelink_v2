"""IMU HIL tests."""
from __future__ import annotations

import pytest

import imu_smoke


def bus_args(bench):
    """The I2C bus of the bare cases: its pins and the unit that serves them."""
    pins = {'sda': bench.inventory.pin_for('aux_sda'), 'scl': bench.inventory.pin_for('aux_scl')}
    return {**pins, 'unit': bench.board.module_units('bus.i2c', pins)['unit']}


@pytest.mark.parametrize('model', ('bno055', 'mpu6050'))
@pytest.mark.hil(
    group='buses',
    needs=('bare',),
    image='normal',
    drives=('aux_sda', 'aux_scl'),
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
        **bus_args(bench),
        model=model,
        cli=device,
    )


@pytest.mark.parametrize('model', ('bno055', 'mpu6050'))
@pytest.mark.hil(group='buses', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-IMU-VDEV',),
                 every_vdev=True)
def test_imu_vdev(device, bench, scenario, model):
    """The full checks on vdev's simulated sensor, for the MPU6050 with its recovery and faults, then without one."""
    for more in ({'recovery': model == 'mpu6050'}, {'missing_sensor': True}):
        imu_smoke.run(bench.cli_path, device.endpoint, modules='sim', **bus_args(bench), model=model,
                      scenario=scenario, cli=device, **more)


@pytest.mark.hil(group='buses', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-IMU-NOISE-VDEV',),
                 every_vdev=True)
def test_imu_noise_vdev(device, bench, scenario):
    imu_smoke.run(bench.cli_path, device.endpoint, modules='sim', **bus_args(bench), model='mpu6050',
                  scenario=scenario, cli=device, noise=True)
