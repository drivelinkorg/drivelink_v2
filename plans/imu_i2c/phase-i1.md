# I1 — Shared I2C register client and sample state

The plan for phase I1 of [IMU I2C](roadmap.md#i1--shared-i2c-register-client-and-sample-state),
agreed on 2026-12-19. Progress, results and the handoff are in the PR
description. It implements design §3 with D-7 and D-26.

**Goal:** move the parts the BNO055 and the MPU6050 will share out of
`mod_imu_bno055` with no behaviour change. The BNO055 module and `imu.mock`
then use the shared code. No wire, descriptor or diagnostic change.

**Not in scope:**
- the type rename, the `model` param and the `mod_imu_i2c` component (I2);
- the BNO055 calibration codec, its modes and `modeAvailability`, which stay
  BNO055-specific;
- any change to the `I2cRegisters` interface or the bus budget (D-17, I7).

## Part 1 (cloud)

Needs nothing from the user's PC. Set up with `sh tools/setup_linux.sh
base` and `arm` (as root where it says). ESP-IDF v5.5.2 is optional: if it
can't be installed, `fw-s3` is left to CI. Read the `CLAUDE.md` files on
the path of every file you edit: `firmware/CLAUDE.md` and
`firmware/components/CLAUDE.md`.

1. **The I2C register client in `mod_bus`.** Add
   `include/mod_bus/i2c_register_client.hpp` and
   `src/i2c_register_client.cpp`:
   - `mod_bus::RegisterDevice` is the blocking register interface
     (`read(reg, out)`, `write(reg, bytes)`, `delayMs(ms)`). It moves here
     unchanged from `mod_imu_bno055::Bus`, with its comment on blocking use
     and tick-rounded waits.
   - `mod_bus::I2cRegisterClient` implements `RegisterDevice` over
     `I2cRegisters` for one address:
     - a write prefixes the register in one fixed buffer of 1 + 22 bytes,
       `kMaxRegisterWriteBytes` = 22, and refuses an empty or longer
       payload with -1, as `RegisterBus::write` does today;
     - a read is one register select and a repeated-START read.
   - The start sequence is a function over `I2cRegisters` with no
     `InstanceContext` inside, so a fake `I2cRegisters` can test it. It
     attaches the address with its sample budget and runs the client's
     init callback. When init fails and `recoverStartupFault()` returns
     true, it runs init once more. When init fails, it detaches. It returns
     the error and the stage: the caller's bus stage for an attach failure,
     or the stage init reported. The callback is a template parameter or a
     non-owning callable: no `std::function`, no allocation.
   - A small helper resolves a `bus.i2c` ref to its `I2cRegisters` (null
     when the ref is unset or the interface is missing). The module still
     calls `ctx.fail` itself, with the same stages and arguments as today:
     `(2, -1, address)` for an unresolved bus, `(2, err, address)` for an
     attach failure, `(stage, err)` for init.
   - Add the source to `mod_bus/CMakeLists.txt` (IDF and native) and to the
     explicit source list in `firmware/targets/stm32h723/CMakeLists.txt`.
     Document the client in `mod_bus/README.md`.
   - Tests: a new `firmware/test/native/tests/test_i2c_register_client.cpp`,
     registered in `firmware/test/native/CMakeLists.txt`, with a scripted
     fake `I2cRegisters`. It covers:
     - an attach error returns the bus stage and runs no init;
     - success attaches once with the requested budget;
     - an init failure with recovery true retries once, then succeeds or
       detaches;
     - an init failure with recovery false detaches without a retry;
     - the init stage passes through;
     - a write carries the register byte first;
     - a 22-byte write passes and a 23-byte or empty write is refused;
     - a read sends one select byte.
2. **IMU sample status and divisors in `mod_imu_bno055`.** Add
   `include/mod_imu_bno055/sample_status.hpp` (with `src/sample_status.cpp`
   if it needs one) and `include/mod_imu_bno055/divisors.hpp`. I2 moves
   them into `mod_imu_i2c`.
   - `SampleStatus` holds `valid`, `age_us`, `count`, `available` and the
     last sample time. It has:
     - `age(now)`: today's saturation, `UINT32_MAX` before the first sample;
     - publish with a validity and an availability: count, age 0, time;
     - invalidate (valid false, age advanced);
     - the read-midpoint timestamp;
     - raising and clearing `ReadFailed` for an instance and a code.
   - `AxisDivisors` binds three param ids and divides a 3-vector. One
     table drives the gyro, accel, linear-accel, gravity and mag binds and
     the per-axis division, which removes the repeated lines
     (`module.cpp` 98–103 and 156–161 today). The temperature divisor
     stays a float with today's rounding.
   - Tests: a new `firmware/test/native/tests/test_imu_sample.cpp`. It
     covers age saturation at both ends, publish and invalidate, the
     midpoint, and divisors bound per axis and applied per axis.
3. **The BNO055 module and `imu.mock` move onto them.**
   - `State` composes `SampleStatus` in place of its own `valid`, `age_us`,
     `count`, `available` and `last_sample_us`. The signal binding order
     and ids don't change. `State::publish` keeps the BNO055 rule (valid
     for modes 1–12, availability from `modeAvailability`).
   - `module.cpp` uses `I2cRegisterClient`, the start function and the
     divisor table. `RegisterBus` and `bindScales` go.
   - `mod_imu_bno055/bus.hpp` becomes `using Bus = mod_bus::RegisterDevice;`
     with a comment that I2 removes the alias (D-26). `mod_imu_bno055` then
     needs `mod_bus` publicly: `REQUIRES mod_bus` in IDF, `PUBLIC
     drivelink_mod_bus` natively.
   - `mod_mock`'s `imu.mock` uses the same `State` and `SampleStatus`.
   - `firmware/test/native/tests/test_imu_modules.cpp`,
     `fake_imu_bus.hpp` and `fake_imu_bus.cpp` stay byte-identical. Check
     with `git diff --exit-code origin/main -- <files>` and name the result
     in the PR.
   - Update `mod_imu_bno055/README.md` (the source table: the adapter now
     in `mod_bus`, the sample status and divisors) and
     `firmware/components/CLAUDE.md` only if its pointer changes.
4. **Duplication and plans.**
   - Run `python tools/dup.py update` for the groups that went stale. The
     candidates are the `module.cpp` groups at 98–103 and 156–161, and
     possibly 7–15 (against `servo_pwm.cpp`). Don't
     edit `tools/dup/baseline.yaml` by hand. A new copy flagged by the gate
     is shared or accepted with a reason (docs/agent-workflow.md,
     Duplication).
   - If the code ends up differing from design §3 or D-26, update them in
     this PR. Notes for I2 go in its roadmap section.

## Gate

- The affected checks: `native`, `dup`, `fw-h723`, `fw-s3` (or left to
  CI), and `host-linux` (vdev links `mod_mock`). Run `python
  tools/validate.py affected` before pushing. ci:full: no.
- No size or `max_run_us` record (workflow Gate: I3, I6, I7).

## Part 2 (bench PC, `/bench-run`)

Firmware on the device changes, so the bare-board IMU checks run on both
targets (workflow Gate). They use the runner's standing approval for
declared-unconnected pins.

- **B0, ESP32-S3:** flash the branch's normal image, then `python
  tools/hil.py run --affected origin/main`. It must include
  `test_imu.py::test_imu_mock`, `test_imu.py::test_imu_missing_sensor` and
  `test_conformance.py`; add them with `--only` if the selection leaves
  one out.
- **B1, STM32H723:** `python tools/hil.py run --board h723 --affected
  origin/main`, with the H723's conformance and IMU cases.
- The real BNO055 checks stay deferred (#136, #153, workflow Bench).
- Log each run in `plans/hardware-log.md`; the numbers go in the PR.

## Exit criteria

- The two new native test files pass, and `test_imu_modules.cpp` passes
  with its file unchanged.
- The BNO055 start, tick and action behaviour, its diagnostics and its
  descriptor are unchanged; no generated file changes.
- No `RegisterBus` or `bindScales` left in `mod_imu_bno055`. The stale
  duplication groups are gone, and the gate passes.
- The selected CI jobs pass, B0 and B1 pass, and the PR is ready for
  review.

**Size:** about 600–800 changed lines. **Ratings:** D 4, I 8.
