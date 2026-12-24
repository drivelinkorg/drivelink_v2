# I7 — FIFO and the gyro-bias action

The plan for phase I7 of [IMU I2C](roadmap.md#i7--fifo-and-the-gyro-bias-action),
agreed on 2026-12-24. Progress, results and the handoff are in the PR
description. It implements design §5 (FIFO) and the bias action of §4, with
D-13, D-17 and D-58 to D-63.

**Goal:** the MPU6050 model of `imu.i2c` loses no sample between ticks. It
reads the sensor's FIFO, fuses every sample with its own time step, publishes
the newest one with its real age, and measures its own gyro bias on request.
The BNO055 keeps its behaviour.

**Wire change (approved with this plan):**
- param 106 `mpu6050.sample_rate_div`: default 0 → 4 (200 Hz);
- action 774 `calibrate_gyro_bias`, paused, no arguments or results;
- Detail `SensorMoving` = 82, sent as `Busy/SensorMoving`;
- diag code 7 `FifoOverflow` (counter, warning);
- `InitFailed` stage 7: a sample rate above 1 kHz, the rate in Hz in arg1.

Only the descriptor and registry hashes change: no `protocol_version` or
`VERSION` bump, as for D-30 and D-33.

**Not in scope:** the self-test and every check with a real MPU6050 (I9,
D-63); six-face accel calibration (D-13); a GUI panel (I8); the guide pages.

## Checked in planning

RM-MPU-6000A-00 rev 4.0 (SparkFun's copy, the revision I3 used):

- FIFO_EN (0x23, §4.7): bit 7 temperature, 6–4 gyro X/Y/Z, 3 accel. Data
  enters at the sample rate, in register order (§4.33), so 0xF8 gives
  14-byte frames: accel, temperature, gyro.
- USER_CTRL (0x6A, §4.29): bit 6 FIFO_EN, bit 2 FIFO_RESET, which resets the
  buffer when set while FIFO_EN is 0 and clears itself. The buffer's content
  otherwise survives anything but a power cycle.
- FIFO_COUNT_H/L (0x72, 0x73, §4.32): bytes in the FIFO; reading the high
  byte latches both.
- FIFO_R_W (0x74, §4.33): on overflow the oldest data is lost; an empty FIFO
  returns the last byte again.
- The accel updates at 1 kHz whatever the sample rate (§4.2).

Not stated there, so relied on only in simulation until I9: that a burst read
at 0x74 stays on that register, and that the count reads full after an
overflow.

## Design

**Each sampling tick**, in this order:

1. If the FIFO needs a restart: write USER_CTRL 0x04, then 0x40, and end the
   tick. The first tick, the end of a reinit's settle, an overflow, a failed
   FIFO read and the bias action ask for one.
2. About once a second a readback, alternating 0x19–0x1C and
   USER_CTRL/PWR_MGMT_1. It is an extra transfer, so it costs no sample.
3. FIFO_COUNT. A count above 1010 bytes (no room for another frame) is an
   overflow: `FifoOverflow` counts, the sample turns invalid, and the FIFO
   restarts, because 1024 isn't a multiple of 14 and the frame boundaries are
   lost. A count that isn't whole frames waits for the next tick; three in a
   row reinitialize.
4. Every whole frame, at most 19 (266 bytes) per transfer.

- **Sample times.** The newest frame's time advances by the sample period per
  frame, held within one period before the count read. The frames of a tick
  share the time since the last one, so a sensor clock that runs fast or slow
  doesn't scale the turn.
- **Stall and failures.** `Stalled` is judged from the FIFO count with D-34's
  time. Three ticks with a failed transfer and no sample between reinitialize.
- **Budget** (D-17). A model gives transfers and bytes for a tick period; the
  module sets them again when the loop's period changes. The in-tick credit is
  capped at the client's whole estimate, however many transfers it makes.

## Part 1 (this session)

1. **Definitions:** the wire change above and the descriptions;
   `python tools/gen/gen.py`. Tests: `gen.py --check`.
2. **Bus budget** (`mod_bus`): `RegisterBudget` in `attachRegisters`, a call
   to change it while running, the capped credit. Tests:
   `test_hardware_bus.cpp`, `test_i2c_register_client.cpp`, with the aux
   expectations unchanged.
3. **The simulated MPU6050** (`i2c_sim`): FIFO_EN, USER_CTRL, the count and
   the data register, overflow, and hooks for a read that fails part way and
   for stray bytes. Tests: `test_i2c_sim.cpp`.
4. **Driver and model:** the tick above, per-sample fusion (D-49), stage 7,
   the reinit's FIFO step in place of the Data Ready enable, and the sample's
   real age. Tests (`test_imu_mpu6050*.cpp`): no sample lost over late ticks
   and readbacks, the yaw with a fast and a slow sensor clock, overflow, a
   part-failed read, stray bytes, stage 7, the stall sweep, live loop rate.
   BNO055 expectations unchanged.
5. **`calibrate_gyro_bias`** (D-61): 160 samples at 200 Hz with the
   configured range and filter; refuses on a spread or a mean too large for a
   sensor at rest; proposes params 107–109, which marks the configuration for
   SAVE. The orientation takes its tilt again and keeps the heading. Tests:
   still, moving, a bus failure, a stalled sensor, the config restored,
   SAVE and reboot; `WrongModel` on a BNO055.
6. **`host/test/imu_smoke.py`:** the MPU6050's bias comes from the action,
   and on vdev a turning sensor is refused. Tests: `hil-unit`; CI runs
   `host-integration`.
7. **Docs and plans:** `imu.md`, the `mod_bus`, `mod_imu_i2c` and `i2c_sim`
   READMEs, design, the hardware checklist, I8's and I9's sections, the
   decisions index; the firmware size on both targets.

## Gate

The affected CI jobs. The firmware size delta on both targets, from committed
trees.

## Part 2 (bench PC, `/bench-run`)

Bare boards only (D-63).

- **B0.** Flash the branch's normal image on the ESP32-S3 and the H723.
- **B1, ESP32-S3 bare:** `python tools/hil.py run --affected origin/main`,
  with `test_imu.py` for both models and `test_conformance.py`.
- **B2, STM32H723 bare:** `python tools/hil.py run --board h723 --affected
  origin/main`, and `aux_bus_bench.py --main h723 --confirm-bare-board`: the
  bus budget still detects and clears an overload.

**Deferred to I9**, in the [hardware
checklist](../hardware-checklist.md#mpu6050): everything with a real sensor,
including what I3 and I6 deferred, and the sensor loop's `max_run_us`.

## Exit criteria

- Steps 1–7 done, the affected CI jobs green, B0–B2 passed.
- The BNO055 and aux expectations are unchanged.
- The deferred checks are in the hardware checklist with pass criteria and
  named in I9.

**Size:** about 1800–2300 lines without generated files. Difficulty 7,
importance 7.
