---
name: IMU I2C (MPU6050)
prefix: I
branch_prefix: imu_i2c
base: main
roadmap: roadmap.md
state: active
---

# IMU I2C (MPU6050) — Workflow

Phases run with `/phase imu_i2c [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds. Each phase branches `imu_i2c-phase-<id>` from
`origin/main` and opens its PR into `main`.

## Read

- [design.md](design.md), all of it, in every phase.
- The IMU contract [docs/protocol/imu.md](../../docs/protocol/imu.md), the
  [IMU module README](../../firmware/components/mod_imu_i2c/README.md) and the
  [bus modules README](../../firmware/components/mod_bus/README.md).
- For I2 and I3 (wire changes):
  [docs/protocol/definitions.md](../../docs/protocol/definitions.md) and
  the Python HIL reference rule in [protocol/CLAUDE.md](../../protocol/CLAUDE.md).
- For I2, I4, I5 and I8: [host/gui/CLAUDE.md](../../host/gui/CLAUDE.md) and
  the [calibration panel README](../../host/gui/modules/imu.i2c/README.md).
- For I6: [vendor/README.md](../../vendor/README.md) and the notices rule in
  [firmware/CLAUDE.md](../../firmware/CLAUDE.md).

## Parts

- **Part 1** runs in a cloud session: code, native tests, docs, Linux checks.
- **Part 2** runs on the bench PC with `/bench-run`: the bare-board checks
  and the real MPU6050 breakout (D-21). The PR stays a draft until Part 2
  passes or its checks are deferred to the
  [open hardware checks](../hardware-checks/README.md).

## Extra rules

- These descriptor and wire changes are approved, each in the phase its
  decision names:
  - D-3: type 48 renamed to `imu.i2c` with the `model` param, the MPU6050
    params (ids from 102) and the address range widened for 0x68 (I2, I3);
  - D-4: the `WrongModel` Detail (I3);
  - D-10: `available` bit 9, relative yaw (I6);
  - D-13: the `calibrate_gyro_bias` action (I7);
  - D-58 and D-61: `InitFailed` stage 7, the default sample-rate divider and
    `SensorMoving` = 82 (I7);
  - D-18: the diag codes and the `InitFailed` stages 5 and 6 (I3);
  - D-32 and D-33: the MPU6050 params 103–112 and `WrongModel` = 75 with
    no version bump (I3).

  D-23 needs no descriptor change. Each phase plan settles with the user
  which versions a change bumps (M14 added Detail 74 without a core version
  bump). Any other wire change, and any change to a safety rule (D-19),
  needs the user's approval first.
- The BNO055 model keeps its behaviour and contract unless a decision says
  otherwise. I1 and I2 must leave the BNO055 native tests passing with
  unchanged expectations; a test change in those phases needs a reason in
  the PR.
- No DMP image enters the repo from any source (D-2). Third-party driver code
  is a reference only (D-1); any code taken from a permissive source carries
  its notice.
- Datasheet facts that a phase relies on are recorded in design.md §7 with
  their source, revision and section.

## Facts to check

- Against PS-MPU-6000A-00 rev 3.4 and RM-MPU-6000A-00 rev 4.2 (I3): accel
  sensitivity, the temperature formula, the DLPF table and delays, the
  sample-rate formula, the FIFO size and overflow behaviour (I7), reset and
  start-up timing, whether reading INT_STATUS clears DATA_RDY, and the
  self-test limits (I9).
- x-io Fusion (I6): no allocation, the inputs' units, a warning-free C build
  on ESP-IDF 5.5.2 and the pinned Arm GCC, and its licence file at the pinned
  commit.
- The breakout's WHO_AM_I value and pull-ups (I3, Part 2).

## Gate

- I2 and I3 change the wire: `ci:full` on their PRs.
- I4 and I5 change the host's simulation and tests: the affected host jobs
  on Windows and Linux, and `ros`.
- I6 adds a vendored library and changes the wire (D-10): `ci:full`, and
  `python tools/vendor.py --check` locally.
- I3, I6 and I7 record the firmware size delta on both targets and the
  sensor loop's `max_run_us` in the PR.
- I1, I2, I3, I6 and I7 change device firmware: their Part 2 runs the
  bare-board IMU checks on the S3 and the H723 (`test_imu`,
  `test_conformance`). I3 and I6 also run the real breakout.

## Bench

- I3, I6 and I9 run the real MPU6050 before the PR is ready, unless the board
  is unavailable; the check is then deferred to `plans/hardware-checks/` with
  its pass criteria.
- The BNO055 physical checks stay deferred (#136, #153); I1 and I2 rely on
  native tests and the bare-board missing-sensor test.

## Related initiatives

- [HIL automation](../hil_automation/workflow.md): D2 (the BNO055 I2C
  target) sees the type renamed to `imu.i2c` in I2, the register models
  move into the vdev simulation library in I4 and `imu.mock` retire in I5. A phase that changes what D2 assumes edits its
  roadmap section.
- [Code duplication](../code_duplication/workflow.md): I1 removes baseline
  groups in `mod_imu_bno055`; expect conflicts with X9a
  (`firmware/test/native/tests/test_imu_modules.cpp`), X6 (the GUI panel)
  and X9b (`host/test/`, the ROS harness).
- [Aux controller](../aux_controller/workflow.md) (paused): I7 changes the
  `I2cRegisters` budget API that shares `bus.i2c` with `link.aux`; it must
  keep the aux budgets unchanged.
