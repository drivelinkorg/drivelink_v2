# I3 — MPU6050 model (MVP)

The plan for phase I3 of [IMU I2C](roadmap.md#i3--mpu6050-model-mvp),
agreed on 2026-12-20, with D-38 (the Data Ready enable) added in step 0.
Progress, results and the handoff are in the PR
description. It implements design §2 (the `mpu6050` value and its items),
§4 (the model), §5 (one point sample per tick) and §9 (ROS) with D-4, D-8,
D-9, D-12, D-14 to D-16, D-18, D-19, D-24 and D-31 to D-38.

**Goal:** `imu.i2c` with `model: mpu6050` runs a real MPU6050 at 0x68 or
0x69, from our own register driver. It publishes `accel.*`, `gyro.*` and
`temperature` with `valid`, age, count and `available`, and recovers on
its own from a stall, a reset or a lost sensor. The BNO055's behaviour and
its native test expectations stay the same.

**Wire change (approved, D-3, D-4, D-18, D-32, D-33):**
- `model` gains `mpu6050: 1`;
- the MPU6050 params, ids 103–112;
- Detail `WrongModel` = 75;
- the diag codes `Reinit`, `Saturated` and `Stalled`;
- `InitFailed` stages 5 and 6;
- the descriptions of `address` and `available`.

Only the descriptor and registry hashes change. There is no
`protocol_version` or `VERSION` bump (D-33). `ci:full` runs on the PR.

**Base (D-36):** the branch starts at X4's head
(`claude/nifty-euler-892q1a`, #332), and the PR targets that branch until
#332 merges into `main`. Then merge `origin/main` into this branch and
retarget the PR to `main`; never rebase. #332 merges before I3 does.

**Not in scope:**
- the FIFO, `attachRegisters` transfer counts (D-17), `FifoOverflow`, the
  `calibrate_gyro_bias` action and self-test (I7);
- fusion, orientation and setting `available` bit 9 (I6);
- vdev registering `bus.i2c` or `imu.i2c` (I4);
- an MPU6050 GUI panel (I8);
- the user guide pages (`/guide`). Only the regenerated
  `guide/src/data/generated.json` is committed here.

## Part 1 (cloud)

Part 1 needs nothing from the user's PC. Set up with
`sh tools/setup_linux.sh base`, `arm`, `host` and `dup` (as root where it
says), and `ros` if the `ros` check can run here. ESP-IDF v5.5.2 is
optional: if it can't be installed, `fw-s3` and the S3 size figure are left
to CI and Part 2. Before editing a file, read the `CLAUDE.md` files on its
path: `protocol/CLAUDE.md`, `firmware/CLAUDE.md`,
`firmware/components/CLAUDE.md`, `host/CLAUDE.md`, `host/gui/CLAUDE.md`
and `host/ros/drivelink_hardware/CLAUDE.md`.

0. **Facts.** Check design §7's "To verify" list against
   PS-MPU-6000A-00 rev 3.4 and RM-MPU-6000A-00 rev 4.2 (workflow, Facts to
   check), plus the facts this plan relies on:
   - the reset bit (PWR_MGMT_1 bit 7) and the wait after it (the plan
     uses 100 ms);
   - the gyro start-up time (the plan uses a 50 ms settle);
   - that DATA_RDY_INT stays set until INT_STATUS is read while
     INT_PIN_CFG.INT_RD_CLEAR = 0 (the reset value);
   - the gyro output rate: 8 kHz for DLPF_CFG 0 and 7, 1 kHz otherwise;
   - burst-write auto-increment over 0x19–0x1C;
   - the sensor axes figure, for the frame in `imu.md`.

   Record each fact in design §7 with its source, revision and section.
   If a source can't be fetched from the cloud, record which copy was used
   instead, and list in the PR what is left unchecked. If a fact differs
   from this plan, stop and ask the user.

1. **Definitions** (`protocol/defs/`).
   - `imu.i2c.yaml`:
     - `model` `values: {bno055: 0, mpu6050: 1}`;
     - `address` description: "start() accepts only the model's addresses
       (BNO055 0x28 or 0x29; MPU6050 0x68 or 0x69).";
     - `available` description: name the bits, and say bit 9 (yaw
       relative) is set from I6.
   - New params (D-32), each with "MPU6050 only." in its description:

     | Id | Name | Type | Default | Flags |
     |---|---|---|---|---|
     | 103 | `mpu6050.gyro_range` | enum `dps_250: 0, dps_500: 1, dps_1000: 2, dps_2000: 3` | `dps_500` | `reboot_required` |
     | 104 | `mpu6050.accel_range` | enum `g_2: 0, g_4: 1, g_8: 2, g_16: 3` | `g_4` | `reboot_required` |
     | 105 | `mpu6050.dlpf` | enum `hz_260: 0, hz_184: 1, hz_94: 2, hz_44: 3, hz_21: 4, hz_10: 5, hz_5: 6` (the DLPF_CFG value) | `hz_44` | `reboot_required` |
     | 106 | `mpu6050.sample_rate_div` | u8 0–255 | 0 | `reboot_required` |
     | 107–109 | `mpu6050.gyro_bias_x/y/z` | f32 rad/s, ±10 | 0 | live |
     | 110–112 | `mpu6050.accel_offset_x/y/z` | f32 m/s², ±50 | 0 | live |

   - `registry.yaml`: `Detail.WrongModel: 75`, under a comment naming
     imu_i2c I3 (D-4, D-33).
   - `diag_codes.yaml` (D-18, D-34, D-35), under the `imu_i2c` source:
     - `InitFailed` arg0 adds "5 MPU6050 identity; 6 MPU6050 config
       readback", and arg1 adds "the WHO_AM_I value read in stage 5";
     - code 4 `Reinit`: counter, warning, "an MPU6050 reinit attempt
       started (stall, readback mismatch or read failures)";
     - code 5 `Saturated`: counter, warning, "a published MPU6050 sample
       had a raw axis at full scale";
     - code 6 `Stalled`: latched warning, non-disarming, not `blocks_arm`
       (D-19), "no new MPU6050 sample within the stall time; clears on the
       next published sample".

     Code 7 is left for `FifoOverflow` in I7.
   - Run `python tools/gen/gen.py` and commit everything it regenerates.
     That includes `type_imu_i2c.hpp`, `registry.hpp`, `diag_codes.hpp`,
     `docs/protocol/types/imu.i2c.md`, `docs/protocol/registry.md`,
     `docs/protocol/diag-codes.md`, `host/data/planning.json` and
     `guide/src/data/generated.json`. Never hand-edit them.
   - `docs/protocol/core.md`: add 75 to the Detail table.
   - The Python HIL reference (`firmware/test/uart_comm/protocol.py`): use
     grep to check whether it names Details or type 48's items. Update it if
     it does, otherwise say in the PR that it doesn't (`protocol/CLAUDE.md`).
   - Tests: `python tools/validate.py --only gen`.

2. **Model interface** (`mod_imu_i2c`, D-27 extended). This step makes
   the changes the MPU6050 needs and leaves the BNO055's behaviour as it is.
   - `readSample` returns an outcome and gets the tick's timing:
     `ReadOutcome readSample(const TickInfo &, Sample &)`.
     - `TickInfo` holds `now_us` and `period_us` from `core::TickContext`.
     - `ReadOutcome` holds a kind and an error. The kinds are `Fresh`
       (publish), `NoNewData` (keep the last sample: `valid` and `count`
       unchanged, age advancing), `NotReady` (`valid` false, e.g. during a
       reinit or settle) and `Failed` (raise `ReadFailed`).
     - The BNO055 returns only `Fresh` or `Failed`.
   - `init` reports an argument as well as the stage:
     `core_os::Err init(InitFailure &)`, where `InitFailure` holds the
     stage and arg1. The module passes arg1 to `ctx.fail`. The BNO055's
     arg1 stays 0.
   - The module applies offsets through the model before the divisors.
     The model fills `accel` and `gyro` already offset; the module's
     divisor and temperature steps are unchanged.
   - `ModelId::Mpu6050 = 1`, and `makeModel` returns
     `mpu6050::Mpu6050`.
   - Tests: `test_imu_modules.cpp` and `test_imu_i2c_model.cpp` pass with
     unchanged BNO055 expectations. Check this with
     `git diff --word-diff` and say so in the PR (workflow, Extra rules).
     A new case covers `NoNewData` (age advances, count and valid kept)
     and `NotReady` (valid false, no `ReadFailed`), through a stub model.

3. **MPU6050 register driver** (`include/mod_imu_i2c/mpu6050/`,
   `src/mpu6050/driver.cpp`, `mod_imu_i2c::mpu6050`). It is pure, per
   instance and over `mod_bus::RegisterDevice` (D-1), written from the
   datasheet. Third-party code is a reference only.
   - Register constants with their datasheet section.
   - `Config` (the four enum and u8 params) gives the expected register
     bytes: SMPLRT_DIV, CONFIG, GYRO_CONFIG and ACCEL_CONFIG, with the
     self-test bits 0. It also gives the scale factors and
     `samplePeriodUs()`, which is (1 + div) / f_gyro, where f_gyro is
     8 kHz for `hz_260` and 1 kHz otherwise.
   - The blocking start (used only in `start()`, where it may sleep):
     1. reset (PWR_MGMT_1 = 0x80), then wait 100 ms;
     2. read WHO_AM_I and require exactly 0x68 (D-12). A wrong value, or
        a bus error, fails stage 5 with the value read (0 on a bus error)
        in arg1;
     3. wake with PLL X (PWR_MGMT_1 = 0x01);
     4. burst-write 0x19–0x1C, then INT_ENABLE = 0x01 (DATA_RDY_EN,
        D-38);
     5. read back 0x19–0x1C, PWR_MGMT_1 and INT_ENABLE. A mismatch fails
        stage 6 with `esp_err` -1, and a bus error fails stage 6 with that
        error.
   - Decoding the 15-byte burst from 0x3A (INT_STATUS, then accel, temp
     and gyro, big-endian):
     - DATA_RDY is INT_STATUS bit 0;
     - accel m/s² = raw / LSB/g × 9.80665;
     - gyro rad/s = raw / LSB/(°/s) × π/180;
     - °C = raw / 340 + 36.53, rounded to i32 (D-8);
     - a per-axis saturation flag at +32767 or −32768.
   - Native tests (`firmware/test/native/tests/test_imu_mpu6050_driver.cpp`):
     - decoding at every range;
     - the temperature formula;
     - saturation at both ends;
     - big-endian sign handling;
     - the config bytes for every enum value;
     - `samplePeriodUs` for every DLPF and divider value.

4. **Register model for tests**
   (`firmware/test/native/tests/fake_mpu6050.hpp/.cpp`).
   - It implements the register map the driver uses, with a reset back to
     sleep (0x40), auto-increment and DATA_RDY. While DATA_RDY_EN is on
     (D-38), DATA_RDY is set at the configured output rate in simulated
     time, and reading INT_STATUS clears it.
   - Fault hooks:
     - NACK and timeout on the next N transfers;
     - a wrong WHO_AM_I;
     - a spontaneous reset (registers back to their reset values, asleep);
     - a stalled DATA_RDY;
     - a config register that reads back changed;
     - a saturated axis;
     - detached and attached (unplug and replug).
   - It is shaped so that I4 can move it into the shared simulation
     library: no test framework inside it.
   - It runs over the real `bus.i2c` through the native fake bus master,
     like `fake_imu_bus`.

5. **MPU6050 model** (`src/mpu6050/model.cpp`), with one transfer per
   regular tick (D-24) and no sleeps in the tick.
   - `addressValid`: 0x68 and 0x69 only. `sampleBytes()` is 15.
   - `availability()`: accel (bit 4), gyro (bit 5) and temperature
     (bit 7). Bit 9 stays clear until I6.
   - Binds and applies `gyro_bias.*` and `accel_offset.*` (live)
     before the module's divisors (D-13, D-32).
   - **Tick state machine:**
     - `Sampling`: read the burst. With DATA_RDY set, return `Fresh`
       (counting `Saturated` once if any axis is saturated; the sample
       stays valid, D-35). With it clear, return `NoNewData`.
     - About once a second (1 s on `now_us`), and only on a tick after a
       sample read, a readback replaces the sample read. It reads
       0x19–0x1C on one turn and PWR_MGMT_1 on the next. It returns
       `NoNewData`.
   - **Stall time (D-34):**
     - T_stall = max(50 ms, 3·max(T_sample, T_tick) + 2·T_tick), where
       T_sample is `samplePeriodUs()` and T_tick is the tick's
       `period_us`.
     - A stall is declared only on a tick that read the burst, saw
       DATA_RDY clear, and finds more than T_stall since the last tick
       that saw it set. DATA_RDY stays latched until INT_STATUS is read,
       so a late tick or a readback tick can't cause a false stall.
     - It needs no param.
   - **Reinit triggers (D-16, D-34):** a stall (latch `Stalled`), a
     readback mismatch, or 3 consecutive failed transfers. Each attempt
     counts `Reinit` once.
   - **Reinit (D-24, D-34):** one register transfer per tick.
     1. reset;
     2. wait 100 ms;
     3. wake with PLL X;
     4. a 4-byte config burst write;
     5. INT_ENABLE = 0x01 (DATA_RDY_EN, D-38);
     6. a readback of 0x19–0x1C;
     7. a 50 ms settle. Each wait is measured on `now_us`.

     Every tick until the settle ends returns `NotReady`. The first
     `Fresh` sample after that clears `Stalled`. A failed transfer or
     readback ends the attempt: the model waits 1 s (`NotReady`) and
     starts again. A failed transfer returns `Failed`, so `ReadFailed`
     latches until the next published sample.
   - **Actions:** the BNO055's action ids (770–773) are refused with
     `InvalidArgument/WrongModel` before any bus access (D-4, D-33). Any
     other id gets `InvalidArgument/UnknownRef`, as today.
   - The BNO055 model refuses no ids beyond today's: it has no MPU6050
     actions to refuse until I7.
   - Build lists: `mod_imu_i2c/CMakeLists.txt`, the H723 source list in
     `firmware/targets/stm32h723/CMakeLists.txt`, and
     `firmware/test/native/CMakeLists.txt`.
   - **Tests** (`test_imu_mpu6050.cpp`, over the real `bus.i2c` and the
     register model):
     - start: identity, init, readback, address 0x68 and 0x69 accepted
       and 0x28 refused at stage 2 with no bus access;
     - a missing sensor fails stage 5;
     - a wrong WHO_AM_I fails stage 5 with the value in arg1;
     - a readback mismatch at start fails stage 6;
     - live samples in SI units, with bias, offsets and divisors applied in
       order;
     - `Saturated` counted and the sample still valid;
     - the stall sweep: every DLPF value × every divider × tick periods
       of 1, 10, 20 and 100 ms, plus random tick jitter (`elapsed` up to 3
       and ±20 % timing), with the 1 s readback running. Over 30
       simulated seconds there is no false stall, and a real stall is
       caught within T_stall plus one tick;
     - slow sampling (divider 255 at the 10 ms tick): `NoNewData` ticks,
       with no stall;
     - a genuine stall gives `Stalled`, `Reinit` and a recovery that
       clears `Stalled`;
     - 3 consecutive read failures give a reinit, and 2 don't;
     - a config readback mismatch at runtime (either readback turn) gives
       a reinit;
     - a spontaneous reset is caught by the stall and recovers;
     - a failed reinit retries after 1 s and counts each attempt;
     - unplug and replug: `ReadFailed`, then reinit attempts, then
       recovery;
     - every tick makes exactly one transfer within the attached budget;
     - `WrongModel` for each BNO055 action, with no bus transfer.

6. **ROS (D-31, replacing D-25)**, in `host/ros/drivelink_hardware` and
   `host/ros/drivelink_bringup`.
   - The sensor param `orientation` is `required` (the default) or
     `unknown`. Unknown values fail configure.
   - `required`: the plugin also subscribes the IMU's `available`.
     Activation fails if the first sample is valid but lacks bit 1
     (quaternion). `read()` returns `ERROR` on any later valid sample
     without it. Both errors name the instance and the fix
     (`orientation=unknown`, or a BNO055 fusion mode).
   - `unknown`: `orientation.*` aren't subscribed and export the identity
     quaternion (w = 1).
   - Bringup:
     - an `imu_orientation` Xacro parameter and launch argument, default
       true;
     - when false, the sensor gets `orientation=unknown`, and the launch
       sets the broadcaster's `static_covariance_orientation` to
       `[-1, 0, 0, 0, 0, 0, 0, 0, 0]` (REP-145's "orientation unknown");
       `imu_sensor_broadcaster` takes covariance only from that static
       param;
     - `controllers.yaml` keeps the default.
   - Follow the plugin's real-time rules: no allocation or logging in
     `read()` beyond what it already does.
   - Tests: `test_mapping.cpp` (the param values and refusal),
     `test_integration.cpp` or the harness (a sample without bit 1
     refused under `required`, identity under `unknown`), and the bringup
     launch with `imu_orientation:=false` if `ros_bringup_check.py` can
     cover it cheaply.
   - READMEs: the plugin's sensor table and the bringup arguments.

7. **GUI panel model read (I2 note, D-20).**
   - `CalibrationPanel.qml` reads `model` from a source the Params filter
     doesn't touch: the instance's layout node params, or its live
     descriptor value. The implementer picks the one the backend already
     exposes and says which in the PR.
   - A hidden Params row must still give `mpu6050`.
   - For `mpu6050` the panel shows the existing note and sends nothing.
   - Tests (`host/gui/tests/test_panels.cpp`): an `mpu6050` instance
     shows the note even with the Params filter hiding `model`.
   - Panel README.

8. **Host tests and tools.**
   - `host/test/imu_smoke.py`:
     - a `--model {bno055,mpu6050}` option that sets `model`, with the
       default address following the model;
     - with `--missing-sensor`, the expected stage follows the model
       (stage 5 for the MPU6050);
     - a `--modules real --model mpu6050` path checks:
       - the instance starts;
       - samples are valid and fresh, with `sample_count` advancing;
       - at rest, |accel| is about 9.81 m/s² (±1.0) and |gyro| is under
         0.1 rad/s, with temperature between 0 and 60 °C;
       - `available` is exactly bits 4, 5 and 7;
       - a BNO055 action is refused with `WrongModel`;
       - `calibration.accel_scale_z = 2` halves `accel.z`;
       - SAVE, reboot and readback of the MPU6050 params;
       - with `--recovery`, an operator-guided unplug and replug sees
         `ReadFailed` or `Stalled`, `Reinit` counted, and valid samples
         again.
   - `host/test/hil/test_imu.py`: `test_imu_missing_sensor` is
     parametrized over both models under the same checklist id.
   - `host/test/hil/_conformance.py`: only if the new params need a case.
   - Tests: `python tools/validate.py --only hil-unit`.

9. **Docs and plans.**
   - `docs/protocol/imu.md`, an MPU6050 section:
     - the addresses, items and defaults;
     - the native frame from the datasheet's axis figure (D-14);
     - units, offsets, then divisors;
     - saturation;
     - recovery, with the stall formula and constants (D-34);
     - the readback;
     - `available` bits;
     - no orientation until I6;
     - `WrongModel`.

     Add the ROS orientation rule (D-31) too.
   - `mod_imu_i2c/README.md`: the file table, the model interface changes
     and the MPU6050 timing and budget.
   - `docs/protocol/core.md` (step 1).
   - `plans/hardware-checklist.md` gets a pending row,
     **MPU6050 breakout (imu_i2c I3)**:
     - wiring: S3, SDA 41, SCL 42, 3V3, GND, AD0 low (0x68);
     - the B3 pass criteria;
     - an H723 breakout row deferred to a later phase that wires it
       (I6's Part 2 names it).
   - `python tools/dup.py update` if the gate needs it. Share or accept
     any new copy with a reason, such as the MPU6050 divisor table or
     the panel.
   - If the code differs from design §2, §4 or §9, or from D-31 to D-35 (and D-38),
     update them here. Notes for I4, I6 and I7 go in their roadmap
     sections: the register model's place, the stall formula with a FIFO,
     and bit 1 with fusion.

## Gate

- `ci:full` (wire change; workflow Gate).
- Local, before pushing: `python tools/validate.py affected`. Expected:
  `gen`, `native`, `hil-unit`, `dup`, `host-linux` with `gui-panels`,
  `agent`, `ros` if it can run here, `fw-h723`, and `fw-s3` when ESP-IDF
  is installed (otherwise left to CI). Name what ran and what is left to
  CI in the PR.
- Size: the firmware image delta (text, data, bss and bin) of this branch
  against its base, for the S3 and the H723, from committed trees. If
  ESP-IDF isn't in the cloud, the S3 figure moves to B0.
- `max_run_us` of the sensor loop with an `mpu6050` instance on the real
  breakout, against an empty sensor loop, is measured in B3.

## Part 2 (bench PC, `/bench-run`)

Firmware behaviour on the device changes, so the bare-board IMU checks run
on both targets, and the real breakout runs on the S3 (workflow Gate and
Bench, D-37). The runner uses its standing approval for pins declared
unconnected. The direct `aux_bus_bench.py` run and the breakout wiring ask
first.

- **B0, set-up:**
  - with the user, confirm the breakout's wiring: S3, SDA 41, SCL 42, 3V3,
    GND, AD0 low (0x68);
  - confirm its pull-ups, and confirm the WHO_AM_I that `start()` reads
    (0x68);
  - record the S3 size delta if Part 1 couldn't;
  - flash the branch's normal image.
- **B1, ESP32-S3 bare:** with the breakout unplugged, run
  `python tools/hil.py run --affected <base>`. It must include:
  - `test_imu.py::test_imu_missing_sensor` for both models: `bno055`
    reports `InitFailed` stage 2 or 3, `mpu6050` reports stage 5, and ARM
    is refused;
  - `test_imu_mock`;
  - `test_conformance.py`.

  Add any of these with `--only` if the selection leaves it out. Check with
  `drivelink-cli items 48` that the device reports the new params and
  `model` `mpu6050`.
- **B2, STM32H723 bare:** run
  `python tools/hil.py run --board h723 --affected <base>`, including the
  missing sensor for both models and conformance. Then, with the user's
  approval, run the H723 bare IMU case of `python host/test/aux_bus_bench.py
  --main h723 --confirm-bare-board --report <path>`.
- **B3, ESP32-S3 with the real MPU6050:**
  - run `python host/test/imu_smoke.py ... --modules real --model mpu6050
    --sda 41 --scl 42 --address 0x68`, with the checks in step 8;
  - then `--recovery`, unplugging and replugging the breakout by hand
    while the user watches;
  - record the sensor loop's `max_run_us` with and without the instance;
  - restore the original layout.
- **Deferred:** the H723 breakout run (checklist row). The BNO055 physical
  checks stay deferred (#136, #153).
- Log each run in `plans/hardware-log.md`, and put the numbers in the PR.

## Exit criteria

- The device reports `model` `mpu6050` and params 103–112. Detail 75 is
  `WrongModel`, the diag codes 4–6 and stages 5 and 6 are documented, and
  the generated files are current.
- The MPU6050 model passes every step 5 test: no false stall across the
  whole DLPF, divider and tick sweep, and a stall, read failures, a
  readback mismatch, a reset and an unplug all recover.
- The BNO055 native tests pass with unchanged expectations.
- The ROS plugin and bringup follow D-31 with tests. The GUI panel shows
  the note for `mpu6050` regardless of the Params filter.
- The S3 and H723 size deltas are in the PR. B1 to B3 pass, or a check is
  deferred with a checklist row. The selected CI jobs (`ci:full`) pass,
  the PR targets `main`, and it is ready for review.

**Size:** about 3000–3600 changed lines, one PR (D-36). **Ratings:** D 7,
I 10.
