# Share `bus.i2c` with `imu.bno055`

Approved on 2026-12-17 for [issue #153](https://github.com/drivelinkorg/drivelink_v2/issues/153). Aux Phase 5 is on `main`. The same change covers ESP32-S3 and STM32H723. Estimate 700–1,200 changed lines excluding generated files.

## Steps

1. Give the IMU a required same-loop `bus` ref with a fresh item ID. `bus.i2c` owns the controller, pins, clock and transfer timeout. Keep the address, mode and calibration IDs so a saved layout can be repaired by adding or selecting the bus, assigning the ref, saving and rebooting. Regenerate the type and registry descriptors. Verify the saved values and ref checks in native tests.
2. Route IMU register reads and writes through the bus's controller on both targets. Share address claims with aux clients, release failed claims, and restore clients after controller recovery. Keep IMU samples on their normal tick and reserve their predicted transfer time alongside aux traffic. Credit at most the smaller of measured and estimated sample time in the bus's pre-end runtime calculation. Keep the existing overload limit and measure the full loop runtime for overruns. Test sharing, address conflicts, failure and recovery, and budget boundaries with the native fake master.
3. Exercise the IMU's paused actions on the shared loop. They run disarmed and are refused while armed when the loop hosts `link.aux`. Update the host smoke checks, component READMEs, protocol documentation and guide, including the upgrade steps and guidance on choosing a loop rate with both clients present.
4. Run focused `gen`, `native`, `hil-unit`, `guide`, `fw-s3` and `fw-h723` checks as applicable, then `quick` before pushing the implementation. Every selected CI job must pass. Record local checks, CI, bench evidence and deferrals in the draft PR.

## Bench and exit criteria

Follow [bench procedures](../../docs/bench.md) for the affected bare-board checks. Use a physical BNO055 by itself, then alongside a real I²C aux. Confirm fresh finite samples, stable cyclic aux replies and acceptable loop runtime and bus diagnostics at the documented clock and loop rate. Restore the saved layout. Ask before driving output pins. Record unavailable hardware and pass criteria in the [hardware checklist](../hardware-checklist.md).
