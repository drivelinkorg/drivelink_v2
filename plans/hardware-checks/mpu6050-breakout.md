---
title: Real MPU6050 breakout
boards: esp32s3, h723
needs: mpu6050
phase: imu_i2c:I9
---

Wire SDA 41, SCL 42, 3V3, GND and AD0 low (address 0x68), with the pull-ups
confirmed. The user watches the unplug and replug, and tilts the breakout. Run it
on the S3, then on the H723 with a breakout wired to it. Bare boards never get a
sample, so the fusion's run time is unmeasured until then.

The first GY-521 did not hold its configuration: with `1 kΩ` or `4.7 kΩ`
pull-ups, on `3.3 V` or `5 V`, at 100 to 400 kHz, it returned to sleep
(`PWR_MGMT_1 = 0x40`) after `wake()`. Without external pull-ups the bus raised
`BusFault`. Use another breakout, or inspect that one's supply and capacitors.

## Run

`python host/test/imu_smoke.py --cli <cli> --endpoint serial://COMn
--modules real --model mpu6050 --sda 41 --scl 42 --address 0x68`, then the
same with `--recovery`. Record the sensor loop's `max_run_us` with and
without the instance. The script restores the original layout. Then, with
the gyro bias set as [imu.md](../../docs/protocol/imu.md#mpu6050-orientation)
says, stream `roll`, `pitch` and `yaw` while the breakout lies flat, is
held against a marked angle (such as a 45° square) about X and then Y, and
turns by 90° counter-clockwise seen from above. For the FIFO, stream
`sample_age_us` and `sample_count` for 60 s at rest at the default 200 Hz,
and again with `mpu6050.sample_rate_div` 0 (1 kHz). For the bias action, run
`calibrate_gyro_bias` at rest, SAVE, reboot and read the params back; then
run it once while the breakout is rocked by hand. Then run both captures
again from the GUI: the instance's Calibration tab, Capture gyro bias, Start.

## Pass

The instance starts. Samples are valid and fresh with
`sample_count` advancing. At rest, |accel| is 9.81 m/s² ± 1.0 and |gyro|
is under 0.1 rad/s once the bias is set, with temperature between 0 and 60 °C, and the axes
match the datasheet's figure (face up, `accel.z` about +9.81 m/s²).
`available` is exactly `0x2BF`. With the bias set, the script finds the
fused tilt within 2° of the accel's, a unit quaternion and |linear_accel|
under 1 m/s². By hand: the marked angle reads within 3°, positive by the
right-hand rule about each axis; the turn reads +90° ± 5°; and flat again,
roll and pitch return within 2°. `max_run_us` with the instance stays under
a tenth of the sensor loop's period, with no overruns. A BNO055 action is refused with
`WrongModel`. `calibration.accel_scale_z` 2 halves `accel.z`. The MPU6050
params survive SAVE and reboot. In both 60 s runs `sample_count` advances at
the loop's rate, `sample_age_us` stays under two loop periods, and
`FifoOverflow`, `Reinit`, `Stalled` and `BusOverloaded` don't count: this is
what shows that a burst read stays on the FIFO's data register, which the
register map doesn't state. The bias action answers OK at rest, |gyro| then
averages under 0.01 rad/s, and the bias survives the reboot; while rocked it
answers `Busy/SensorMoving` and leaves the params alone. In the GUI the capture
at rest ends in "Captured" with live rates near 0; the rocked one is refused
with "The sensor is moving", and the bias in use stays the same. With `--recovery`, the unplug raises
`ReadFailed` or `Stalled`, `Reinit` is counted, and valid samples return
after the replug.
