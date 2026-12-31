---
title: BNO055 full calibration, SAVE and reboot
boards: esp32s3
needs: bno055
---

Wire the sensor to SDA 41 and SCL 42 with I2C pull-ups.

Without calibration (`--skip-calibration`) the real sensor passed. Open: all four
levels at 3, which stayed at 0/3/3/3 in the last attempt and in a separate sensor
app, and the exact profile readback.

## Run

`python host/test/imu_smoke.py --cli <cli> --endpoint serial://COMn --modules real --sda 41 --scl 42 --address 0x28 --calibration-wait 300` on normal firmware. Read the stack marks with `cli task-stats`.

Check the signal groups with the sensor stationary. Reach 3/3/3/3, apply the profile and test boot restore in CONFIG. Verify recovery to NDOF and restoration of the layout and settings.

Invoke `calibrate_gyro_bias`, an action of the MPU6050, on the started BNO055 instance with `cli action`.

## Pass

Fresh samples have plausible quaternion, gravity and temperature values. All four levels reach 3 before capture. The CONFIG profile reads back exactly and all staged parameters survive SAVE and reboot. Mode changes and cleanup pass, and every task retains more than 1 KB of stack space. `calibrate_gyro_bias` is refused with result 1 and detail 75 (`WrongModel`). Check physical orientation and calibration quality on the sensor.
