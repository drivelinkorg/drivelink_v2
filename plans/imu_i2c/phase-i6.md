# I6 — Fusion

The plan for phase I6 of [IMU I2C](roadmap.md#i6--fusion), agreed on
2026-12-24. Progress, results and the handoff are in the PR description. It
implements design §6 (fusion) and the MPU6050's orientation signals of §2,
with D-10, D-11, D-43 and D-45 to D-53.

**Goal:** `imu.i2c` with `model: mpu6050` publishes orientation (quaternion
and Euler), gravity and linear acceleration, computed on the device by x-io
Fusion from the calibrated accel and gyro. Yaw is relative and marked so.
The BNO055 keeps its on-chip fusion and its behaviour.

**Wire change (approved: D-10, D-50):**
- `available` bit 9 is set by the MPU6050 with bits 0–3, so its value is
  `0x2BF`;
- params 113 `fusion.gain` (f32, 0–5, default 0.5) and 114
  `fusion.accel_rejection` (f32, deg, 0–90, default 10, 0 = off), both live;
- the descriptions of `available`, the Euler, quaternion, linear
  acceleration and gravity signals.

Only the descriptor hash changes: no `protocol_version` or `VERSION` bump, as
for D-30 and D-33. `ci:full` runs on the PR.

**Not in scope:**
- the FIFO, per-sample fusion, the `calibrate_gyro_bias` action and
  self-test (I7);
- a run-time gyro bias estimator (D-46);
- an MPU6050 GUI panel or orientation view (I8);
- the user guide pages (`/guide`); only the regenerated
  `guide/src/data/generated.json` is committed here.

## Checked in planning

x-io Fusion v1.3.4, commit `1c688c3e924e22b3173c4475b334a9f2cf48f551` (still
the latest tag on 2026-12-24), read and compiled:

- MIT (`LICENSE.md`, © 2021 x-io Technologies). No allocation and no mutable
  global state; `FusionAhrs` is 124 bytes per instance.
- Inputs are °/s and g; linear acceleration comes out in g, gravity as a unit
  vector.
- `FusionAhrs.c` builds with `-Wall -Wextra -Werror -Wdouble-promotion` on
  GCC 16.2 (MSYS2), the Arm GCC 14.3 of the H723 and IDF 5.5.2's
  xtensa-esp32s3 GCC, about 3.5 KB of text each.
- The library ramps its gain from 10 down to the set value over 3 s after a
  start. `FusionAhrsUpdateNoMagnetometer` also sets the heading to 0 on every
  update of that ramp, and an overrange restarts the ramp, so it would zero
  the yaw. `FusionAhrsUpdate` with a zero magnetometer is the same update
  without that.
- Measured (gain 0.5, rejection 10° and 5 s, 100 Hz): a gyro bias tilts the
  result by 2.0° per °/s at rest; a 0.3 g push for 2 s tilts it by 10.5°
  without the rejection and 0° with it.

## Part 1 (this session)

1. **Vendor the library** (D-11, D-53).
   - `vendor/xio_fusion/`: `LICENSE.md` and, under `Fusion/`, `FusionAhrs.c`,
     `FusionAhrs.h`, `FusionConfig.h`, `FusionConvention.h`, `FusionInline.h`
     and `FusionMath.h`, unmodified, with a `vendor/MANIFEST` entry.
   - A notices entry on both firmware targets, and in `host/notices` and
     `host/gui/notices`, because `drivelink-vdev` links the IMU module and
     ships in the host packages. Regenerate the notices texts.
   - `tools/validation/checks.py`: `vendor/xio_fusion` joins the inputs of
     every check that builds the IMU module, and `imu_fusion` the H723's.
   - Tests: `python tools/vendor.py --check`; `test_affected.py` cases for
     the vendored file and the component.

2. **The component `firmware/components/imu_fusion/`** (D-10, D-53): pure,
   sensor-independent, per instance, in SI units, allocation-free.
   - `OrientationFilter` takes a configuration (nominal sample period, gain,
     rejection angle, gyro range), a first sample or a re-level (tilt from
     the accel, yaw kept), and updates with gyro (rad/s), accel (m/s²) and
     the measured time step.
   - Its output is the quaternion, right-handed Z-Y-X yaw, pitch and roll
     (D-47), gravity and linear acceleration in m/s².
   - It uses `FusionAhrsUpdate` with a zero magnetometer, so yaw is tracked
     through the start-up ramp and an overrange recovery (D-45).
   - README; `native.cmake`, the IDF component and the H723 source list.
   - Native tests (`test_imu_fusion.cpp`): static tilt about each axis from
     the first sample; constant rates about each axis; yaw tracked through
     the ramp; a bias step's tilt and drift; a push with and without the
     rejection; overrange recovery keeping yaw; a re-level after a gap
     keeping yaw; uneven time steps; a start in motion converging; Euler
     signs and ranges; unit quaternions; settings changed live.

3. **Definitions** (`protocol/defs/imu.i2c.yaml`): params 113 and 114 and the
   descriptions above; `python tools/gen/gen.py` and the handbook reference
   (`tools/handbook/reference.py`), committing what they regenerate.
   - Tests: `python tools/validate.py --only gen`.

4. **The MPU6050 model** (`mod_imu_i2c`).
   - The gyro and accel divisors move to the shared instance `State`, bound
     as before, so the model can fuse the values that get published (D-49).
     The publisher still applies every divisor to the published sample.
   - Each fresh sample updates the filter with the time since the last one.
     The first sample, and one after a gap longer than the stall time or a
     reinit, re-levels it (D-48).
   - `availability()` is `0x2BF`.
   - `fusion.*` changes apply at the next sample without a restart.
   - Tests (`test_imu_mpu6050.cpp`): orientation at rest and tilted, yaw at a
     constant rate, bias and divisors reaching the orientation, yaw kept over
     a reinit and an unplug, live settings, `available`, one transfer per
     tick unchanged. BNO055 expectations unchanged.

5. **ROS** (D-51, D-43).
   - Bringup: a launch argument `imu_yaw_relative` (default false). When
     true, the launch sets the IMU broadcaster's
     `static_covariance_orientation` to a small roll and pitch variance and
     a very large yaw variance. Together with `imu_orientation:=false` it is
     refused.
   - The harness can start its IMU as an `mpu6050` at 0x68. An integration
     test activates under the default `orientation=required` and reads a unit
     quaternion whose yaw follows vdev's 0.1 rad/s.
   - `ros_bringup_check.py --mock` covers the covariance of
     `imu_yaw_relative:=true` with an MPU6050, and of
     `imu_orientation:=false`.
   - Tests: `ros`; READMEs of the plugin and the bringup.

6. **`host/test/imu_smoke.py`**, model `mpu6050`: `available` is `0x2BF`; it
   averages the gyro at rest and sets `mpu6050.gyro_bias_*` (D-46), then
   checks a unit quaternion, gravity against accel, linear acceleration near
   0 and the tilt; on vdev also the yaw rate. Tests: `hil-unit`,
   `host-integration`.

7. **Docs and plans:** `imu.md` (orientation, relative yaw, bias, settings,
   gaps), the `mod_imu_i2c`, `i2c_sim` (if touched) and host READMEs,
   `firmware/README.md`, design §2, §4, §6 and §7, the hardware checklist and
   I7's roadmap notes; `python tools/decisions.py`; `dup.py update` if the
   gate needs it.

## Gate

- `ci:full` (a new vendored library and a wire change; workflow Gate).
- `python tools/vendor.py --check` locally.
- The firmware size delta on both targets, from committed trees.

## Part 2 (bench PC, `/bench-run`)

Bare boards only (D-52).

- **B0.** Flash the branch's normal image on the ESP32-S3 and the H723.
- **B1, ESP32-S3 bare:** `python tools/hil.py run --affected origin/main`,
  with `test_imu.py` (both models' missing sensor, the mock) and
  `test_conformance.py`.
- **B2, STM32H723 bare:** `python tools/hil.py run --board h723 --affected
  origin/main`, with `test_conformance`, and `aux_bus_bench.py --main h723
  --confirm-bare-board` for the missing `imu.i2c`.

**Deferred to I7** (D-52), in the [hardware
checklist](../hardware-checklist.md#mpu6050): the real breakout on the S3 and
on the H723, with orientation at rest and through a marked tilt, and the
sensor loop's `max_run_us` with fusion. A bare board never gets a sample to
fuse, so I6 has no measured run time.

## Exit criteria

- Steps 1–7 done, CI green with `ci:full`, B0–B2 passed.
- The BNO055 native expectations are unchanged.
- The deferred checks are in the hardware checklist with pass criteria and
  named in I7.

**Size:** about 1600–2000 lines excluding the vendored and generated files.
Difficulty 6, importance 8.
