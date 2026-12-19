# IMU I2C (MPU6050) — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. Notes for
a later phase go in that phase's section below.

When a phase starts, its detailed plan is made with the user and recorded
once in `phase-<id>.md`, linked from its section here, in that phase's own
PR. Part 1 runs in a cloud session; Part 2 runs the bench steps on the bench
PC ([workflow](workflow.md#parts)).

---

## I0 — Plan

**Scope:** this folder, the root `CLAUDE.md` row, and notes in the HIL
automation and code duplication roadmaps.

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

**Depends on:** I0.

**Gate:**
- The affected checks.
- Part 2: bare-board `test_imu` and `test_conformance` on the S3 and the
  H723.

---

## I2 — `imu.i2c` in place, with a model setting

**Scope:**
- Type 48 is renamed to `imu.i2c` with its diagnostic source, and gains the
  `model` param (`bno055` only for now). The component becomes `mod_imu_i2c`
  with a per-model driver interface (D-3).
- The generated headers and docs, `docs/protocol/imu.md`, the
  conformance lists and the `tools/hil.py` mapping are updated. The Python
  HIL reference is updated if it names the type.
- The calibration panel moves to `host/gui/modules/imu.i2c/` and becomes
  model-aware (D-20).
- `host/test/imu_smoke.py`, the hardware checklist rows and the
  READMEs that name the type are updated.

**Depends on:** I1.

**Gate:**
- `ci:full` (wire change).
- Part 2: bare-board `test_imu`, and `test_conformance` on both MCUs.

---

## I3 — MPU6050 model (MVP)

**Scope:**
- The `mpu6050` model value and its items: ranges, DLPF, divider, bias and
  offsets, the address range, and `available` bit 9 reserved for I6
  (design §2).
- The new `WrongModel` Detail (D-4), in firmware, host, docs and the Python
  HIL reference.
- The pure driver:
  - strict identity;
  - init and readback;
  - the 15-byte burst with DATA_RDY;
  - conversion, offsets, divisors and saturation;
  - automatic reinit with a settle time (D-9, D-12, D-15, D-16).
- Diagnostics: the `InitFailed` stages, `Reinit`, `Saturated` and `Stalled`
  (D-18).
- A native MPU6050 register model with fault injection, and module tests
  over `bus.i2c`.
- `docs/protocol/imu.md` (the MPU6050 section, frames, recovery) and the
  module README.
- Hardware-checklist rows for the real breakout.

**Depends on:** I2.

**Gate:**
- `ci:full` (wire change).
- Size and `max_run_us` deltas.
- Part 2:
  - a bare-board missing sensor on S3 and H723 for model `mpu6050`;
  - the real breakout on the S3 (and the H723 if wired): identity, live
    samples, unplug and replug recovery, divisors, SAVE and reboot.

**Notes from earlier phases:**
- From I0: confirm the breakout's pins and its WHO_AM_I value before Part 2.
  Verify the datasheet facts in design §7.

---

## I4 — Simulated I2C sensors on `bus.sim`

**Scope:**
- `bus.sim` gains I2C register devices from the BNO055 and MPU6050 register
  models. vdev registers `imu.i2c` (D-6).
- These move from `imu.mock` to `imu.i2c` on vdev:
  - the GUI panel tests;
  - the ROS harness and integration tests;
  - `imu_smoke.py`;
  - `installed_gui_smoke.py`;
  - `ros_state_check.py --mock`;
  - conformance.

**Depends on:** I3.

**Gate:** the affected checks (the host jobs on Windows and Linux, `ros`).

---

## I5 — Retire `imu.mock`

**Scope:**
- Remove the `imu.mock` type, keeping id 114 reserved, along with its
  `mod_mock` instance, GUI alias, `test_imu_mock` and documentation (D-5).
- Update the hardware checklist rows that used the mock.

**Depends on:** I4.

**Gate:**
- The affected checks.
- Part 2: bare-board `test_conformance` on both MCUs.

---

## I6 — Fusion

**Scope:**
- Vendor x-io Fusion (`vendor/MANIFEST`, `notices.json` on both targets)
  (D-11).
- The pure fusion component, wrapping it per instance.
- The MPU6050 model publishes orientation, gravity and linear
  acceleration, with `available` bit 9 (D-10).
- Synthetic-motion accuracy tests.
- A ROS mapping check on vdev.
- `imu.md` explains relative yaw.

**Depends on:** I3, and I4 for the vdev check.

**Gate:**
- `ci:full` (new vendored library).
- `tools/vendor.py --check`.
- Size and `max_run_us` deltas.
- Part 2: the real breakout's orientation at rest and through a marked
  tilt.

---

## I7 — FIFO, gyro-bias action and self-test

**Scope:**
- `attachRegisters` with a transfer count, keeping aux budgets unchanged
  (D-17).
- FIFO reads: condensing or per-sample fusion, overflow (`FifoOverflow`),
  reconstructed timestamps, and a default output rate within the bus
  budget.
- The paused `calibrate_gyro_bias` action (D-13).
- Optionally, a self-test action with the datasheet limits.

**Depends on:** I3, I6.

**Gate:**
- The affected checks.
- Size and `max_run_us` deltas.
- Part 2: the real breakout's FIFO rate, overflow, bias action, SAVE and
  reboot; aux budgets on a shared bus if an aux is wired.

---

## I8 — MPU6050 GUI panel (optional)

**Scope:** a GUI panel for the MPU6050 model: bias capture and an
orientation view (D-20).

**Depends on:** I7.

**Gate:** the affected checks (the GUI jobs).
