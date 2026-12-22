# I4 — Register-level IMU simulation on vdev

The plan for phase I4 of
[IMU I2C](roadmap.md#i4--register-level-imu-simulation-on-vdev), agreed on
2026-12-21. Progress, results and the handoff are in the PR description. It
implements design §8 (simulation) with D-23 and D-39 to D-44.

**Goal:** vdev runs the real `bus.i2c` and `imu.i2c` over a simulated I2C
master that hosts the BNO055 and MPU6050 register models. The host tests
that used `imu.mock` for the GUI calibration panel, the ROS harness and
integration tests, `imu_smoke.py`, `installed_gui_smoke.py`,
`ros_state_check.py --mock` and conformance run on `imu.i2c` instead.
`imu.mock` itself stays until I5.

**No wire change:** no descriptor, Detail, diag code or version changes.
No device firmware behaviour changes: the only firmware-tree code added is
native-only (`i2c_sim`, never built for a target). No `ci:full`.

**Not in scope:**
- retiring `imu.mock`, its HIL `test_imu_mock`, the guide's screenshot
  scenarios in `host/gui/tests/scenarios.py`, and the synthetic `imu.mock`
  (type 114) snapshots in `test_backend.cpp`, `test_monitor.cpp` and the
  ROS `test_mapping.cpp` (I5, D-43);
- a GUI shell test with a live `mpu6050` instance (I8, D-43);
- a ROS check with an `mpu6050` sensor on vdev (I6, D-43);
- fusion (I6), the FIFO and the bias action (I7);
- the user guide (`/guide`).

## Decisions taken in planning

- **D-39:** the register models live in a new native-only component,
  `firmware/components/i2c_sim/`. vdev's `bus_master` I2C implementation
  lives in `host/vdev/src/`; the native tests keep `fake_bus_master` and
  install the same models through thin adapters.
- **D-40:** every opened `bus.i2c` unit on vdev hosts a BNO055 at 0x28 and
  0x29 and an MPU6050 at 0x68 and 0x69; any other address NACKs. One
  deterministic motion source: a constant 0.1 rad/s yaw about +z with
  gravity on +z, no noise; `imu-motion RATE` changes the rate.
- **D-41:** the BNO055 model's CALIB_STAT reads 0 after a reset and 0xFF
  once its offset registers have been written in CONFIG mode; offsets and
  SIC read back what was written.
- **D-42:** fault hooks are `--scenario-file` actions keyed by unit and
  address.
- **D-43:** I4's new MPU6050 coverage on vdev is `imu_smoke.py`; the other
  `imu.mock` users named above move to I5, I6 and I8.
- **D-44:** Part 1 runs in a cloud session; Part 2 runs on the user's PC
  with `/bench-run`: the local Windows and WSL host checks and a look at
  the GUI on vdev. Bare boards run only if device firmware changed.

## Part 1 (cloud)

Part 1 needs nothing from the user's PC. Set up with
`sh tools/setup_linux.sh base`, `host` and `dup` (as root where it says),
and `ros` if it can run here. In I3 the cloud proxy refused
`codeload.github.com`, so `host-linux`, `agent`, `deb` and `ros` stopped at
configure: try them once; if they still can't configure, leave them to CI
and Part 2 and say so in the PR. `native`, `gen`, `dup` and `hil-unit` ran
in I3's container.

Before editing a file, read the `CLAUDE.md` files on its path:
`firmware/CLAUDE.md`, `firmware/components/CLAUDE.md`,
`firmware/test/CLAUDE.md`, `host/CLAUDE.md`, `host/gui/CLAUDE.md` and
`host/ros/drivelink_hardware/CLAUDE.md`.

1. **The `i2c_sim` component** (`firmware/components/i2c_sim/`, D-39,
   D-40, D-41). Native only: add it to `firmware/components/native.cmake`
   (a `drivelink_i2c_sim` library, in `DRIVELINK_NATIVE_FIRMWARE_TARGETS`),
   never to a target build. With a README. No test framework inside.
   - **A register bus:** devices by 7-bit address, a write (register byte,
     then data) and a register-select read; an absent address NACKs.
     Per-address hooks: the next N transfers fail with a NACK or a
     timeout, unplug (every transfer NACKs) and replug (the device powers
     on again). A held-line flag: while set every transfer times out and
     the master reports SDA low; clearing the lines frees it.
   - **A motion source:** yaw about +z at a settable rate (default
     0.1 rad/s), gravity on +z, integrated on the device's clock;
     deterministic, no noise. Both models read it.
   - **The MPU6050 model**, moved from
     `firmware/test/native/tests/fake_mpu6050.hpp/.cpp` with its fault
     hooks, clock (simulated, or a real clock with `useClock`) and trace.
     It takes its accel and gyro from the motion source unless a test set
     raw values (the native tests keep setting them). Keep `sleep()`
     adding to the time only on a simulated clock: on a real clock the
     sleep has already passed.
   - **The BNO055 model**, grown from
     `firmware/test/native/tests/fake_imu_bus.cpp` (which keeps every
     check it makes today: page, CONFIG-only registers, mode-switch timing
     of 19 ms into CONFIG and 7 ms out, its error codes):
     - CHIP_ID 0xA0, PAGE_ID, OPR_MODE, PWR_MODE, UNIT_SEL, AXIS_MAP,
       TEMP_SOURCE, SYS_TRIGGER (reset) and SYS_STATUS 0 in CONFIG, 5 in
       fusion modes, 6 in non-fusion modes, as the driver expects;
     - the 0x08–0x3D block the driver bursts, in the units UNIT_SEL
       selects (the driver writes 0x06: m/s², rad/s, radians, °C):
       accel, mag, gyro, Euler, quaternion, linear acceleration, gravity
       and temperature from the motion source, with only what the mode
       produces (no fusion outputs outside fusion modes, no mag in modes
       without it);
     - CALIB_STAT per D-41; the offset (0x55–0x6A) and SIC (0x43–0x54)
       registers keep what was written;
     - a reset (SYS_TRIGGER or `spontaneousReset`) returns to CONFIG with
       CALIB_STAT 0.
     Read the BNO055 driver (`mod_imu_i2c/src/bno055/driver.cpp`) and
     model for every register, value and timing it relies on, and record
     any datasheet fact the model adds in design §7 with its source.
   - **Test adapters:** `fake_imu_bus` and `fake_mpu6050` become thin
     wrappers that install the library's models on `fake_bus_master`
     (and, for `fake_imu_bus`, keep the `mod_bus::RegisterDevice` view
     the BNO055 tests use). `test_imu_modules.cpp`,
     `test_imu_i2c_model.cpp`, `test_imu_mpu6050.cpp` and
     `test_imu_mpu6050_driver.cpp` keep every expectation; a changed
     include or fixture line needs a reason in the PR.
   - Tests: a new `firmware/test/native/tests/test_i2c_sim.cpp`: NACK of
     absent addresses, the failure, unplug, replug and held-line hooks,
     the motion source (yaw after a time, gravity), the BNO055 block per
     mode (fusion and non-fusion, units), CALIB_STAT before and after
     offsets, reset back to CONFIG, and the MPU6050 taking its samples
     from the motion source. `python tools/validate.py --only native`.
     Then `python tools/dup.py update` and share or accept any new copy
     with a reason.

2. **vdev hosts the sensors** (`host/vdev/`, D-23, D-40, D-42).
   - `host/vdev/src/i2c_master_sim.cpp`: vdev's implementation of the
     `bus_master` I2C symbols `bus.i2c` links (`I2cMaster`,
     `i2cFailure`, the pin checks, `sleepMs`, `kI2cCallToRequestUs`, and
     any other symbol the link needs, such as `Boot0` or `SpiMaster` if
     `mod_bus` pulls them in; keep those minimal). Each opened unit gets
     its own `i2c_sim` bus with the four sensors on `core_os::nowUs`. The
     pin checks follow vdev's board (`--board`), as the core already does.
     `sleepMs` sleeps for real. Transfers keep `bus.i2c`'s timeout and
     error mapping, so a NACK is `Aborted` and a timeout `Timeout`.
   - The sensors power on when vdev starts and keep their state across
     REBOOT, as a sensor does when the MCU resets; a new process powers
     them on again.
   - Register `mod_bus::kI2cType` and `mod_imu_i2c::kType` in vdev's type
     table (`main.cpp`) and link `drivelink_i2c_sim`.
   - Scenario actions (D-42), each printing `SCENARIO` like the others:
     - `imu-motion RATE` (rad/s, for every simulated IMU);
     - `i2c-fail UNIT ADDR nack|timeout N` (N up to 1000);
     - `i2c-unplug UNIT ADDR` and `i2c-replug UNIT ADDR`;
     - `imu-reset UNIT ADDR` (a spontaneous reset: the MPU6050 back to
       sleep, the BNO055 back to CONFIG);
     - `i2c-hold UNIT on|off`.
   - `host/vdev/README.md`: What runs (vdev registers `bus.i2c` and
     `imu.i2c`, the four sensors, the motion), the new scenario actions
     in the table, and the timing note (the BNO055's 400 ms start wait
     and mode switches run on real time).
   - Tests: built and run by the host checks (steps 3 to 6). In the cloud
     at least compile `drivelink-vdev` if `host-linux` configures.

3. **Conformance** (`host/test/hil/_conformance.py`).
   - `bus.i2c` and `imu.i2c` leave `EXPECTED_UNREGISTERED['vdev']`; vdev's
     GPIO conformance covers `bus.i2c`'s pins with its synthetic GPIOs.
   - `('imu.i2c', 'calibration_apply')` stays `Skip`.
   - Tests: `python tools/validate.py --only hil-unit`; `host-hil-vdev`
     runs conformance on vdev (host checks).

4. **`imu_smoke.py` on the simulated sensors** (`host/test/`).
   - A new `--modules sim` (vdev only): a `bus.i2c` instance on vdev's
     pins and an `imu.i2c` at the model's default address, for
     `--model bno055` and `--model mpu6050`, with a `--scenario-file` for
     the hooks.
     - Both models: start, live samples that follow the motion (yaw
       changes at the set rate; `imu-motion 0` stops the gyro), divisors,
       SAVE and reboot.
     - `bno055`: `calibration_write`, `calibration_apply` and
       `calibration_read` round trip, with levels 0 before and 3 after
       (D-41).
     - `mpu6050`: the start, sample, `WrongModel`, divisor and SAVE/reboot
       checks of the I3 note; `--recovery` driven by `i2c-unplug` and
       `i2c-replug` instead of the operator (`ReadFailed` raised and
       cleared, `Reinit` counted, samples valid again), then by
       `imu-reset` (`Stalled` raised and cleared). An unplugged sensor
       NACKs, so it never raises `Stalled`.
     - A missing sensor: unplug before REBOOT gives `InitFailed` with the
       model's stage (bno055 2 or 3, mpu6050 5) and ARM is refused.
   - `host/test/integration.py` runs the sim smoke for both models in
     place of the mock smoke. The HIL `test_imu_mock` stays (I5).
   - Tests: `hil-unit` for any pure helper; the smoke runs in
     `host-integration` (host checks).

5. **GUI** (`host/gui/tests/`, `host/test/installed_gui_smoke.py`).
   - `test_panels.cpp`'s live `calibrationPanel` test runs on a
     `bus.i2c` + `imu.i2c` (`bno055`) layout on vdev, with files of type
     `imu.i2c`. Keep every step it checks today: levels 0 until applied,
     Read blocked, refused imports send nothing, a foreign device's file
     warns, review and cancel, apply then two fresh samples, staged
     params, Read and Export round trip, and the panel's memory across
     nodes. The pure-logic cases that name `imu.mock` stay until I5.
   - `installed_gui_smoke.py`'s layout puts `bus.i2c` and `imu.i2c` in
     the sensor loop in place of `imu.mock`.
   - Tests: `gui-panels` and `gui-backend` in the host checks; the
     installed smoke runs in CI's `linux-install`.

6. **ROS** (`host/ros/drivelink_hardware/test/`, `host/test/`).
   - The harness (`harness.cpp`, `harness.hpp`) adds a `bus.i2c` and an
     `imu.i2c` (`bno055`, its default `startup_mode`) on the sensor loop
     in place of `imu.mock`; the error texts name `imu.i2c`.
   - `test_integration.cpp`: the D-31 case (valid samples without
     orientation) uses `imu.i2c` with `startup_mode` 7 (AMG); the other
     IMU cases follow the harness.
   - `ros_state_check.py --mock` (and `ros_bringup_check.py`,
     `ros_command_check.py` where they share its layout) uses `bus.i2c`
     + `imu.i2c`. Its "IMU at rest" check runs for real with
     `imu-motion 0` instead of being skipped; the turning check reads the
     0.1 rad/s default.
   - Tests: `ros` (host checks, WSL or CI).

7. **Docs and plans.**
   - `firmware/components/i2c_sim/README.md` (new), `host/vdev/README.md`
     (step 2), `firmware/components/mod_imu_i2c/README.md` (where the
     register models now live), `firmware/components/mod_mock/README.md`
     (vdev no longer needs `imu.mock` for the host tests),
     `docs/protocol/imu.md` (vdev runs the real type), `host/README.md`
     and `docs/architecture.md` where they say vdev has no I2C or uses
     `imu.mock`, `docs/development.md` if a check's description changes,
     and `tools/agent_docs.yaml` if it indexes the new README.
   - The HIL automation roadmap's D2 note names `i2c_sim` as the models'
     home.
   - If the code differs from design §8 or D-39 to D-43, update them in
     this PR. Notes for I5 go in its roadmap section (what still uses
     `imu.mock`).

## Gate

- The affected checks (workflow Gate: the host jobs on Windows and Linux,
  and `ros`). No `ci:full`.
- Local in the cloud, before pushing: `python tools/validate.py affected`.
  Expected to run: `native`, `gen`, `dup`, `hil-unit`; `host-linux`,
  `agent` and `ros` if they configure. Name what ran and what is left to
  CI and Part 2 in the PR.
- No size or `max_run_us` figures: no device firmware change.

## Part 2 (user's PC, `/bench-run`)

- **B0, local host checks:** on Windows, `python tools/validate.py
  affected` (`host-win` with the GUI tests, `host-integration` and
  `host-hil-vdev`; `host-linux`, `agent` and `ros` through WSL). Fix
  failures, push, and name the results in the PR.
- **B1, GUI on vdev by hand:** the `GUI on vdev` launch with a `bus.i2c`
  and two `imu.i2c` instances, `bno055` at 0x28 and `mpu6050` at 0x68:
  - live values follow the turning motion;
  - the calibration panel applies a file and reads it back on the
    `bno055`, and shows the note on the `mpu6050` with the Params filter
    hiding `model`;
  - `i2c-unplug 0 0x68` raises `ReadFailed` and counts `Reinit`;
    `i2c-replug 0 0x68` clears it and the samples are valid again;
  - `imu-reset 0 0x68` raises `Stalled`, which clears after a `Reinit`.
  Screenshots as evidence.
- **B2, only if device firmware changed:** bare-board `test_imu` and
  `test_conformance` on the S3 and the H723 (`tools/hil.py run
  --affected`). Otherwise record "not needed" with the reason.
- No bench hardware is needed for B0 or B1, and no hardware-log row unless
  B2 runs.

## Exit criteria

- vdev registers `bus.i2c` and `imu.i2c`, hosts the four sensors with
  the D-42 hooks, and its README says so.
- `i2c_sim` passes its native tests, and the IMU native tests pass with
  unchanged expectations.
- The GUI calibration panel's live test, the ROS harness and integration
  tests, `imu_smoke.py` (both models), `installed_gui_smoke.py`,
  `ros_state_check.py --mock` and vdev conformance run on `imu.i2c`.
- No descriptor or device firmware change. The selected CI jobs pass, B0
  and B1 pass, and the PR is ready for review.

**Size:** about 2000–2800 changed lines, one PR. **Ratings:** D 6, I 7.
