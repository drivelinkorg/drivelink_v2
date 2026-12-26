# IMU I2C (MPU6050) — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md`, linked from its section here, in that phase's own
PR. Part 1 runs in a cloud session; Part 2 runs the bench steps on the bench
PC ([workflow](workflow.md#parts)).

Each section gives a rough size: changed lines of code, tests and docs,
excluding generated outputs. Every phase stays under the workflow's limit
of about 4000; a phase plan that finds more splits the phase.

---

## I0 — Plan

**Scope:** this folder, the root `CLAUDE.md` row, and notes in the HIL
automation and code duplication roadmaps.

**Depends on:** none.

**Gate:** `python tools/validate.py --only gen` (docs links).

---

## I1 — Shared I2C register client and sample state

**Scope:**
- A shared pure component holding the register-bus adapter, the I2C client
  start sequence (resolve, attach, init, one recovery retry, roll back), the
  sample bookkeeping (valid, age, count, available, publish, `ReadFailed`)
  and the divisor binding (design §3, D-7).
- `mod_imu_bno055` and `imu.mock` move onto it, with no behaviour change.
- Native tests for the component. `test_imu_modules.cpp` passes with
  unchanged expectations.
- Duplication baseline groups removed with `tools/dup.py update`.

**Size:** about 600–900 lines.

**Depends on:** I0.

**Gate:**
- The affected checks.
- Part 2: bare-board `test_imu` and `test_conformance` on the S3 and the
  H723.

**Plan:** [phase-i1.md](phase-i1.md).

---

## I2 — `imu.i2c` in place, with a model setting

**Scope:**
- Type 48 is renamed to `imu.i2c` with its diagnostic source, and gains the
  `model` param (`bno055` only for now). The component becomes `mod_imu_i2c`
  with a per-model driver interface (D-3).
- `retired: true` entries for the old param ids 1, 2, 4, 5 and 7, which
  today are retired only in a YAML comment.
- The generated headers and docs, `docs/protocol/imu.md`, the
  conformance lists and the `tools/hil.py` mapping are updated. The Python
  HIL reference is updated if it names the type.
- The calibration panel moves to `host/gui/modules/imu.i2c/` and becomes
  model-aware (D-20).
- `host/test/imu_smoke.py`, the hardware checklist rows and the
  READMEs that name the type are updated.
- Also (D-27 to D-30): the `Model` interface with the BNO055 as its
  first implementation, `address` widened to 40–105 with a per-model
  check, the calibration file writing `imu.i2c` and accepting legacy
  `imu.bno055` files, and no version bump beyond the descriptor hash.

**Size:** about 800–1200 lines, mostly renames across firmware, host and
docs.

**Depends on:** I1.

**Gate:**
- `ci:full` (wire change).
- Part 2: bare-board `test_imu`, and `test_conformance` on both MCUs.

**Plan:** [phase-i2.md](phase-i2.md).

**Notes from earlier phases:**
- From I1 (D-26): remove the `mod_imu_bno055::Bus` alias and point the
  drivers and `fake_imu_bus` at `mod_bus::RegisterDevice`. Move
  `sample_status` and `divisors` into `mod_imu_i2c` with the rest of the
  component.
- From I1: each model driver starts through `mod_bus::startRegisterClient`
  with its own init callable (the module still calls `ctx.fail`), and
  declares its divisors as an `AxisDivisorRow` table, bound with
  `bindAxisDivisors` and applied with `applyAxisDivisors`. The BNO055
  table's rows are an accepted `coincidental` dup group; a second model's
  table may need the same.

---

## I3 — MPU6050 model (MVP)

**Scope:**
- The `mpu6050` model value and its items: ranges, DLPF, divider, bias and
  offsets, 0x68 and 0x69 in the model's address check (I2 widened the
  range, D-28), and `available` bit 9 reserved for I6 (design §2).
- A second `Model` implementation beside the BNO055 (D-27).
- The new `WrongModel` Detail (D-4), in firmware, host, docs and the Python
  HIL reference.
- The pure driver:
  - strict identity;
  - init and readback;
  - the 15-byte burst with DATA_RDY;
  - conversion, offsets, divisors and saturation;
  - automatic reinit with a settle time (D-9, D-12, D-15, D-16);
  - one transfer per tick: the reinit writes one register per tick, and a
    config readback replaces the sample read about once a second (D-24).
- Diagnostics: `InitFailed` stages 5 (identity) and 6 (config), keeping
  stages 2–4; `Reinit`, `Saturated` and `Stalled` (D-18).
- ROS: orientation is declared per sensor (`orientation` `required` or
  `unknown`) and checked against `available` bit 1, with bringup's
  `imu_orientation` argument setting the static covariance, its READMEs
  and `imu.md` (D-31, replacing D-25).
- The GUI panel reads `model` from a source the Params filter doesn't
  touch (the I2 note below).
- A native MPU6050 register model with fault injection, and module tests
  over `bus.i2c`.
- `docs/protocol/imu.md` (the MPU6050 section, frames, recovery) and the
  module README.
- Hardware-checklist rows for the real breakout.

**Size:** about 3000–3600 lines, the largest phase, kept as one PR (D-36).

**Depends on:** I2.

**Gate:**
- `ci:full` (wire change).
- Size and `max_run_us` deltas.
- Part 2:
  - a bare-board missing sensor on S3 and H723 for model `mpu6050`;
  - the real breakout on the S3 (D-37): identity, live samples, unplug
    and replug recovery, divisors, SAVE and reboot.

**Plan:** [phase-i3.md](phase-i3.md). Branches from X4 (#332) and retargets
`main` once #332 merges (D-36).

**Notes from earlier phases:**
- From I0: confirm the breakout's pins and its WHO_AM_I value before Part 2.
  Verify the datasheet facts in design §7.
- From I2 (D-27, D-28): add `mpu6050` to `model` in `imu.i2c.yaml`, to
  `ModelId` and to `makeModel`, put the model in `mod_imu_i2c/mpu6050/`
  ([mod_imu_i2c README](../../firmware/components/mod_imu_i2c/README.md),
  Adding a model), and make its `addressValid` accept 0x68 and 0x69. The
  `address` description names only the BNO055's addresses: add the
  MPU6050's. `sampling()` is the model's "the tick reads" check (BNO055:
  not in CONFIG). `Sample` and `State` are the BNO055's types; the MPU6050
  fills `accel`, `gyro` and `temperature` and leaves the rest at their
  defaults, or I3 moves them out of `bno055/`.
- From I2 (D-20): the GUI panel reads `model` from the Layout params rows,
  which the Params filter can hide; a hidden row reads as `bno055`. Before an
  `mpu6050` instance can be shown, read the model from a source the filter
  doesn't touch (the layout node or live descriptors) so the panel never
  shows BNO055 content for it.

---

## I4 — Register-level IMU simulation on vdev

**Scope:**
- A vdev implementation of `bus_master::I2cMaster` that hosts register
  devices by address, with the pin checks `bus.i2c` needs. vdev registers
  the real `bus.i2c` and `imu.i2c` (D-23, design §8).
- The BNO055 and MPU6050 register models move from the native tests into a
  library shared by vdev and the native tests, with plausible motion and
  vdev-only fault hooks.
- These move from `imu.mock` to `imu.i2c` on vdev:
  - the GUI panel tests;
  - the ROS harness and integration tests;
  - `imu_smoke.py`;
  - `installed_gui_smoke.py`;
  - `ros_state_check.py --mock`;
  - conformance (`bus.i2c` and `imu.i2c` leave vdev's unregistered list).
- No descriptor changes.

**Size:** about 1500–2500 lines.

**Depends on:** I3.

**Notes from earlier phases:**
- From I3: the MPU6050 register model is
  `firmware/test/native/tests/fake_mpu6050.hpp/.cpp`, installed on
  `fake_bus_master` at 0x68 and 0x69 (other addresses NACK). It runs on a
  simulated or the real clock, latches DATA_RDY only while DATA_RDY_EN is
  set, and has the fault hooks the model tests use (failed transfers, a
  wrong WHO_AM_I, a spontaneous reset, a stalled Data Ready, corrupted
  config, a stuck sample, unplug and replug, a transfer trace). Move it into
  the shared library with the BNO055 model. `imu_test_support.hpp` holds the
  tests' shared scheduling arrangement.
- From I3: the GUI panel reads `model` from the layout node's `enumParams`.
  Its live shell test still runs on `imu.mock`; once vdev hosts `imu.i2c`,
  add an `mpu6050` instance with the Params filter hiding `model`.
  `imu_smoke.py --model mpu6050` refuses `--modules mock`; on vdev it can
  run the start, sample, `WrongModel`, divisor and SAVE/reboot checks.

**Gate:**
- The affected checks (the host jobs on Windows and Linux, `ros`).
- Part 2 on the user's PC (D-44): the local Windows and WSL host checks,
  and the GUI on vdev by hand. Bare boards only if device firmware
  changed.

**Plan:** [phase-i4.md](phase-i4.md) (D-39 to D-44). An `mpu6050` GUI
shell test moves to I8, an `mpu6050` ROS check on vdev to I6, and
`scenarios.py`, `test_imu_mock` and the synthetic `imu.mock` snapshots to
I5 (D-43).

---

## I5 — Retire `imu.mock`

**Scope:**
- Remove the `imu.mock` type, keeping id 114 reserved, along with its
  `mod_mock` instance, GUI alias, `test_imu_mock` and documentation (D-5).
- Update the hardware checklist rows that used the mock.
- Move the `imu.mock` users I4 left (D-43): the guide's screenshot
  scenarios in `host/gui/tests/scenarios.py` (the guide's screenshots
  change; `/guide` catches up), the HIL `test_imu_mock` on vdev and the
  bare board, and the synthetic type 114 snapshots in
  `host/gui/tests/test_backend.cpp`, `test_monitor.cpp`, the pure cases
  of `test_panels.cpp` and the ROS `test_mapping.cpp`.

**Size:** about 1000 lines without generated files.

**Depends on:** I4.

**Notes from earlier phases:**
- From I4: two more `imu.mock` users stay until I5. `installed_gui_smoke.py`
  uses `bus.i2c` + `imu.i2c` only with `--vdev`; against a physical device
  it keeps `imu.mock`, because a `bus.i2c` there would drive SDA and SCL
  on a board that may have no sensor (decide with the user what it uses
  once the mock is gone). `imu_smoke.py`'s default `--modules mock` (the
  HIL `test_imu_mock`) goes with the mock; `--modules sim` covers vdev.
- From I4: vdev's simulated sensors and their scenario hooks are in
  [host/vdev/README.md](../../host/vdev/README.md#simulated-i2c-sensors);
  `test_imu_mock`'s vdev run can move to `imu_smoke.py --modules sim`.

**Gate:**
- The affected checks.
- Part 2: bare-board `test_conformance` on both MCUs, and `test_core` on the
  S3 (D-57).

**Plan:** [phase-i5.md](phase-i5.md) (D-54 to D-57).

---

## I6 — Fusion

**Scope:**
- Vendor x-io Fusion (`vendor/MANIFEST`, `notices.json` on both targets)
  (D-11).
- The pure fusion component, wrapping it per instance.
- The MPU6050 model publishes orientation, gravity and linear
  acceleration, with `available` bit 9 (D-10).
- Synthetic-motion accuracy tests.
- A ROS mapping check on vdev, with an `mpu6050` sensor on the simulated
  bus (D-43).
- `imu.md` explains relative yaw.
- The live params `fusion.gain` and `fusion.accel_rejection` (D-50), and
  bringup's `imu_yaw_relative` argument (D-51).

**Size:** about 1000–1500 lines, excluding the vendored files.

**Depends on:** I3, and I4 for the vdev check.

**Notes from earlier phases:**
- From I3 planning (D-31): with fusion, an `mpu6050` instance sets
  `available` bit 1, so it runs under the ROS default `orientation`
  `required`. Update `imu.md`, the plugin README and the bringup docs that
  tell MPU6050 users to pass `imu_orientation:=false`.
- From I3: the MPU6050 model's `available` is the constant `kAvailable`
  (bits 4, 5 and 7) in `mpu6050/model.hpp`; fusion makes it depend on
  whether fusion has converged, adding bits 0–3 and 9. `imu.md`'s Model
  mpu6050 section says "no orientation until I6", and
  `ros_bringup_check.py` was not extended for `imu_orientation:=false` in
  I3: cover both settings there if the mapping check needs it.

**Gate:**
- `ci:full` (new vendored library).
- `tools/vendor.py --check`.
- Size deltas.
- Part 2: bare-board `test_imu` and `test_conformance` on the S3 and the
  H723. The real breakout runs and `max_run_us` move to I7 (D-52).

**Plan:** [phase-i6.md](phase-i6.md) (D-45 to D-53).

---

## I7 — FIFO and the gyro-bias action

**Scope:**
- `attachRegisters` with a transfer count, keeping aux budgets unchanged
  (D-17).
- FIFO reads at 200 Hz by default, with every sample fused and the newest one
  published, overflow (`FifoOverflow`), reconstructed sample times, and
  `InitFailed` stage 7 above 1 kHz (D-58 to D-60).
- The paused `calibrate_gyro_bias` action (D-13, D-61).

The self-test and the real-sensor checks moved to I9 (D-63).

**Size:** about 1800–2300 lines.

**Depends on:** I3, I6.

**Notes from earlier phases:**
- From I3 planning (D-34): the stall time is derived from the sample
  period and the tick; with the FIFO, re-derive it from the FIFO count
  rather than DATA_RDY.
- From I3 (D-38): `start()` and the reinit write INT_ENABLE = 0x01 (Data
  Ready) and `start()` reads it back at stage 6; the 1 s readback leaves it
  out. With the FIFO, decide which INT_ENABLE bits to set (FIFO_OFLOW_EN for
  `FifoOverflow`) and keep `start()`'s readback, the reinit's write and the
  fake's latch in step. With D-17's transfer count, the readback no longer
  has to take the sample read's place.
- From I6 (D-46, D-49): the gyro and accel divisors are in the shared
  `State`, so each FIFO sample can be corrected and fused with one output
  period as its time step (`imu_fusion::OrientationFilter::update`). The
  filter's nominal `sample_period_s` then becomes the output period, not
  the tick's. Every °/s of bias left tilts the orientation by 2° at the
  default gain, which `calibrate_gyro_bias` should remove.

**Gate:**
- The affected checks.
- Size deltas.
- Part 2: bare-board checks on the S3 and the H723 (D-63).

**Plan:** [phase-i7.md](phase-i7.md) (D-58 to D-63).

---

## I8 — MPU6050 GUI panel (optional)

**Scope:** a GUI panel for the MPU6050 model: bias capture and an
orientation view (D-20), with a live shell test on an `mpu6050` instance
on vdev's simulated bus, the Params filter hiding `model` (D-43; the I3
note under I4).

**Size:** about 800–1200 lines.

**Depends on:** I7.

**Notes from earlier phases:**
- (I7) "Bias capture" is the `calibrate_gyro_bias` action: about 1 s, paused,
  `Busy/SensorMoving` while the sensor moves. It proposes the three
  `mpu6050.gyro_bias_*` params, which SAVE keeps. A slow steady turn passes as
  bias, so the panel should ask for a robot at rest.
- (I7) vdev turns at 0.1 rad/s by default, which the action measures as bias.
  A test needs `imu-motion 0` for a zero bias, or 1 rad/s for a refusal.

**Gate:** the affected checks (the GUI jobs).

**Plan:** [phase-i8.md](phase-i8.md) (D-64 to D-67).

---

## I9 — Real MPU6050 and self-test (optional)

**Scope:**
- Every check with a real MPU6050, on the S3 and then the H723 (D-63): what
  I3 (D-37) and I6 (D-52) deferred, and I7's FIFO rate, overflow, sample age,
  bias action with SAVE and reboot, and the sensor loop's `max_run_us`. The
  fixes they need.
- Optionally a paused `self_test` action. RM rev 4.0 §4.1: gyro at ±250 °/s
  and accel at ±8 g; the response is the output with self-test on minus off;
  its change from the factory trim (registers 0x0D–0x10) must stay within
  ±14 % (PS rev 3.4 §6.1, §6.2). A trim code of 0 gives no trim to compare
  with. A wire change: ask first.

**Size:** about 400–800 lines.

**Depends on:** I7, and an MPU6050 breakout that holds its configuration
(I3's GY-521 fell back to sleep).

**Notes from earlier phases:**
- (I7) The driver relies on two things that the register map doesn't state and
  only the simulation covers: a burst read at 0x74 stays on that register, and
  the count reads full after an overflow. If the first is wrong, every tick's
  samples after the first byte are garbage: check it first.
- (I7) A count of 72 frames leaves 16 bytes free. If the loop's task is
  preempted for two sample periods between that count and the first read, the
  oldest bytes drop and one tick fuses shifted frames before the next count
  shows it. It takes a tick that is already 71 samples late; the simulated time
  stands still within a tick, so no test covers it. If the bench ever shows it,
  lower `kMaxFrames`.
- (I8) The GUI's MPU6050 panel is tested only on vdev, whose gyro has no noise.
  Run one capture from it on the real sensor, and one with the sensor in the
  hand, which must be refused.
- (I7) The limits of `calibrate_gyro_bias` for a sensor at rest come from the
  datasheet's noise figures. Compare them with the real noise at `hz_44` and at
  the widest filter.

**Gate:** the affected checks, and the real breakout with the
[MPU6050 check](../hardware-checks/mpu6050-breakout.md).
