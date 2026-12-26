---
title: BNO055 measurement scale parameters
boards: esp32s3
needs: bno055
---

## Run

Use normal firmware with the measurement scale parameters and a real BNO055 in NDOF. With the device disarmed and the sensor stationary, record a fresh `gravity.z` sample with the Z axis vertical and set `calibration.gravity_scale_z` to 2. Check fresh samples, SAVE, reboot, and check again. Change the divisor in RAM and REVERT. Restore the original divisors, subscription group and layout afterward.

## Pass

`gravity.z` is half the baseline within stationary sensor variation, including after SAVE/reboot and again after REVERT. X/Y gravity and the fused orientation still track the same stationary pose. On riggu, compare repeated marked turns with gyro Z at unity and with the measured divisor. The scaled integral should agree with the physical turn within repeatability before switching the EKF back to `/imu`.
