# I8 — MPU6050 GUI panel

The plan for phase I8 of [IMU I2C](roadmap.md#i8--mpu6050-gui-panel-optional),
agreed on 2026-12-25. Progress, results and the handoff are in the PR
description. It implements the MPU6050 panel of design §9 (D-20), with D-64
to D-67.

**Goal:** the Calibration tab of an `imu.i2c` with model `mpu6050` shows its
live orientation and measures the gyro bias with `calibrate_gyro_bias`. The
BNO055 panel keeps its behaviour.

**Not in scope:** any wire or firmware change; accel offsets; a file for the
bias (SAVE keeps the params); Figma frames (D-67); the guide's pages and
screenshots (`/guide`); a real MPU6050 (I9).

## Design

- **Panel by model** (D-65). `Panel.qml` loads `CalibrationPanel` for
  `bno055` or no `model` param, `Mpu6050Panel` for `mpu6050`, and a note for
  any other model.
- **Cards:** live orientation (shared; its Euler text depends on the model),
  gyro bias, last operation (shared).
- **Bias values** (D-64). Layout's node map gains `numberParams`, the running
  value of every numeric param by name, beside `enumParams`.
- **Capture** (D-66). Capture opens an inline step that asks whether the robot
  stands still and shows the live gyro rates; Start sends the action once.
  - Done needs the ok reply and then two new valid sample counts, as for the
    BNO055's Apply. The card shows the bias before and after, and that Save
    keeps it.
  - A refusal shows the device's reason and says that the bias is unchanged.
  - No reply, a lost link or a panel that unloads mid-capture is recorded as
    "may have run". Nothing is sent again.

## Steps

1. **Backend:** `numberParams` in `connection_layout.cpp`; the custom panel
   rule in `host/gui/CLAUDE.md`. Tests: `test_backend.cpp`.
2. **Bias logic** in `modules/imu.i2c/gyro_bias.hpp/.cpp`: what blocks a
   capture, its states, the bias before and after, the gyro rates. Tests:
   `test_panels.cpp`.
3. **Panel split:** `Panel.qml` by model; finding and sending actions and the
   per-instance memory in one helper that both panels use. Tests: the BNO055
   panel tests, unchanged but for the old MPU6050 note.
4. **The MPU6050 panel** and its bias card.
5. **Live shell test on vdev** (D-43) with an `mpu6050` instance: at rest the
   bias is 0; a turn at 0.1 rad/s is measured as bias; one at 1 rad/s is
   refused and leaves the params; Cancel sends nothing; the panel finds the
   model while the Params filter hides it; unloading mid-capture.
6. **Docs and plans:** the panel README, `design.md`, `imu.md`, design §9,
   I9's notes, the decisions index.

## Gate

The affected CI jobs. No `ci:full` (nothing on the wire) and no bench run
(no firmware change), so there is no Part 2.

## Exit criteria

- Steps 1–6 done and the affected CI jobs green.
- The live test passes for the three motion rates.
- The BNO055 panel tests pass with only the MPU6050 note check changed.

**Size:** about 1000–1300 lines. Difficulty 4, importance 4.
