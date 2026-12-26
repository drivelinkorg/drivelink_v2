---
title: BNO055 and an aux on one I2C bus
boards: esp32s3, h723, s3-aux
needs: bno055
---

The aux-only check on the H723 never reached cyclic on 2026-12-17: check the aux link before adding the sensor.

## Run

Verify the sensor by itself on `bus.i2c` with [bno055-calibration](bno055-calibration.md). Then, under
the bench lock and with the motor and driver supply off, use one
`bus.i2c` for `link.aux` and `imu.i2c` (model `bno055`) on the same non-real-time
loop. Use distinct addresses and the clock the aux image expects. Follow
the [bench rules](../../docs/bench.md#hil-pin-approval).

## Pass

Record fresh finite IMU samples, advancing aux good-cycle
counts with no unexpected lost cycles, loop max runtime and overruns,
and bus diagnostics over a stable run. There should be no `BusFault`
or `BusOverloaded` at the accepted clock and loop rate. Disarmed
calibration and mode changes work, and cleanup restores the saved
layout. On the H723, repeat [bno055-calibration](bno055-calibration.md) too.

**Startup recovery.** On each main board, an approved transient SDA hold during
the first probe clears before startup finishes and the IMU publishes on the
first loop tick. A hold that survives the startup recovery attempt still
prevents ARM, and the failed IMU releases its claim.
