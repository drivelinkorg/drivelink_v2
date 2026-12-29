# SIM7 — Motor, encoder and SPI in vdev, models for both boards

[Roadmap](roadmap.md#sim7--motor-encoder-and-spi-in-vdev) · [Design §9](design.md#models-for-both-boards) ·
Decisions D-33, D-46, D-62 to D-68 · Findings SF-03, SF-04 and SF-14 of the [audit](audit-simulation.md#findings).

**Two parts.** Part 1 is the code, in a cloud session. Part 2 runs on the user's PC with `/bench-run`: Windows, then the bare S3
and the bare H723 (D-68). **No firmware image changes.** Under `firmware/` only native-only code changes (`mod_bus/src/sim/`, `i2c_sim/`,
native tests) and READMEs. If a model needs more than that, stop and ask.

**Size:** 3300 to 3900 lines (*estimate*), one PR even if it grows past 4000 (D-67). **Difficulty 7, importance 7.**

## Order against hw_tests T8

T8 ([PR 556](https://github.com/drivelinkorg/drivelink_v2/pull/556)) rewrites `_conformance.py`, `test_motor.py`, `test_aux.py`, `test_imu.py`, `test_h723_pins.py`,
`aux_bus_bench.py`, `motor_smoke.py` and `imu_smoke.py`. It adds the board adapters' `module_pins()` and `module_units()`, which step 7 builds on, and
puts H7-05 into the same case as S3-10. So steps 1 to 6 don't touch these files, and **step 7 starts only when T8 is on `main`** (D-67):

- Look with `python3 tools/pr.py view 556` after step 6. Merged: take `main` in and go on.
- Not merged: push, bring CI to green, write in the PR description that step 7 waits for T8, tell the user and stop. Never build on T8's branch.

[SIM4a](roadmap.md#sim4a) ([PR 564](https://github.com/drivelinkorg/drivelink_v2/pull/564)) runs at the same time and also edits `host/vdev/src/main.cpp` and `CMakeLists.txt`. Keep the edits there small: options, scenario lines, the type list. Whoever merges second takes `main` in.

## What exists

| Part | Today |
|---|---|
| `host/vdev/src/motor_hw_sim.cpp` | Both factories fail. vdev registers its own list of 13 types |
| `servo_hw_sim.cpp`, `i2c_master_sim.cpp` | The S3's LEDC rules and ESP-IDF's error codes with either board |
| `aux_plant.cpp` | First-order motor for the auxes of `bus.sim`: 2880 counts/s at full duty, 0.1 s |
| `mod_bus/src/sim/bus_sim.cpp` | The simulated aux (`SimHal`, `SimNode`, boot, timers) is private to `bus.sim`, on a made-up S3-like board |
| `integration.py` | Runs `imu_smoke.py` for both sensors, S3 profile only, and checks that `motor_smoke.py --modules real` refuses vdev |
| CTest | `host-hil-vdev-{aux,motor,signals,core}`, S3 profile only |

## Part 1: steps

### 1. Base for models by board

- A static library `drivelink_vdev_models` in `host/vdev/` holds the models. vdev links it, and so does a new program `vdev_model_tests`
  (`host/test/test_vdev_models.cpp`, CTest `host-vdev-models`). It doesn't join `host_tests`, which links stand-ins of its own.
- One place gives the driver errors of the chosen board: ESP-IDF's codes on the S3, negative errno on the H723
  (`firmware/platforms/stm32/bus_master/src/errors.hpp`, `stm32_tim/timer.hpp`, `stm32_i2c/master.hpp`). One call sets the board of all models, in place of `i2c::setBoard`.
- **vdev's types** are `module_catalog::kModuleTypes` and then `bus.sim`. The virtual list in `tools/handbook/target_types.yaml` becomes the physical one plus `bus.sim`; regenerate what is made from
  it (`host/test/handbook_module_types.json`, `guide/src/data/generated.json`, docs) with its generator.
- Until step 2 is done the motor types still fail to open. That is fine inside the branch.

### 2. Motor, encoder and servo

Models behind `mod_motor::hw` and `mod_servo::hw`. Every rule stands in one table in the code, each with its source, and has a test that breaks it.

| Rule | S3 | H723 |
|---|---|---|
| Units | MCPWM 0 to 5, PCNT 0 to 3, LEDC 8 channels on 4 timers | The timers of `hwcaps` that the pin reaches for the function; none that the board reserves (TIM5) |
| Taken unit | `ESP_ERR_INVALID_STATE` | -16. PWM channels of one timer share it at one frequency; an encoder owns its timer; **motors and servos share the same timer table** |
| No such unit, bad or equal pins, frequency out of range | `ESP_ERR_INVALID_ARG` | -22 |
| PWM | A timer for each output; duty cut down to whole ticks of 10 MHz | Duty rounded to whole counts of the period |
| Encoder | 32-bit accumulator; every filter length up to 10 µs | 16-bit timers extended at each read, so more than 32,767 counts between two reads go wrong; TIM2 has 32 bits; filter capped at about 3.73 µs |
| Servo | 14 bits; a frequency timer shared at one frequency | 16 bits; `ledc_timer` must be unset |
| Both | Created forced low. A force holds whatever is written, and never undoes another output's. DIR stays at a zero write | |

- **Sources:** `mcpwm_pool.cpp`, `esp_motor.cpp`, `pcnt_pool.cpp`, `encoder.cpp`, `ledc_pool.cpp` and ESP-IDF v5.5.2; `timer.cpp`, `motor_hw_stm32.cpp`, `servo_hw_stm32.cpp`, `tim_units_h72x.cpp` and RM0468.
  Check each row there first. This table is from reading the drivers, not the manuals.
- **No second version of device code** ([design §9](design.md#principle)): on the H723 use the firmware's own pure parts, which have no registers: `tim_math` (`timeBaseFor`, `dutyToCompare`,
  `scaleTicks`, `inputFilterFor`, `CountExtender`) and `module_adapters/src/pins.cpp` (`findTimerPin`).
- `write()`, `forceLow()`, `releaseForce()`, `read()`, `writeDuty()` and `stop()` stay lock-free and without allocation: the real-time guard and ThreadSanitizer watch them.
- Clocks of the H723 come from its `kClockSummary`, or a copy that a test compares with it.

### 3. The motor plant

- `aux_plant` becomes one plant with a shared first-order motor for the auxes and for the main's own pins, on the same 1 kHz thread. The aux behavior and its numbers don't change.
- **The k-th open encoder follows the k-th open motor,** in the order in which they opened, with the effective duty (0 while forced) and the sign of DIR. A channel that closes and opens again keeps its place only within one boot.
- All attached by default (D-62). New scenario actions, which work before a layout exists and hold across REBOOT:

  | Action | Effect |
  |---|---|
  | `motor-unplug K`, `motor-replug K` | The K-th motor (from 0) of the main's own pins no longer moves its encoder, whose count then stands still; or does again. `all` takes every one |
  | `motor-noise COUNTS [SEED]` | Seeded jitter of up to COUNTS on each encoder reading of the plant, 0 to turn it off |

- Tests: speed and time constant on a simulated time step, reversal, force, pairing with a missing motor, unplug, the same seed gives the same counts.

### 4. I2C errors by board

- `i2c_master_sim.cpp` returns the board's codes for NACK, timeout, bad argument, a taken unit and a missing unit. It takes the units that `hwcaps` lists for the board, and refuses a pin
  without the function on that unit on the H723.
- `kI2cCallToRequestUs` is one link-time constant and stays 33. Name it in vdev's limits.
- Tests: each fault with both boards, and `i2cFailure()` maps each code to the same kind as the driver does.

### 5. `bus.spi` with a simulated aux

- **The aux leaves `bus_sim.cpp`:** `SimHal`, `SimNode`, boot and timers move to `mod_bus/src/sim/sim_aux.{hpp,cpp}`, a move without a change of behavior, in a commit of its own. `bus.sim` and the SPI model both use it.
- **The SPI model** implements `bus_master::SpiMaster`:

  | Rule | S3 | H723 |
  |---|---|---|
  | Units and chip selects | 2 and 3; the chip selects of `hwcaps` (three on SPI3) | 1 to 5, four slots, at most two buses open at once |
  | Real clock | The highest rate of the driver not above the asked one, known from the first `add()` | `stm32_spi::spiDivider`, known from `open()` |
  | A transfer | Pending until its time at the real clock has passed. One for each slot: a second `queue()` is refused without an error. The start time comes with the result | |

- **The aux** on each chip select is a real board of `hwcaps`, since the link refuses any other (D-63): `esp32s3_aux_devkit_spi` with an S3 main, `weact_blackpill_f411_aux_spi` with an H723 main. Its settings come from
  `aux_controller/targets/` where they can be used without copying. It reports vdev's firmware version, so the link comes up. `bus.sim` keeps its made-up board.
- The plant moves its motors like those of `bus.sim`.
- Attached by default. `spi-unplug UNIT SLOT` and `spi-replug UNIT SLOT` act as a lost and a fresh aux: without one, SPI reads zeros.
- **Left out,** named in vdev's limits: ROM recovery and aux updates over `bus.spi` (`bus.sim` has both), and an aux on `bus.i2c`.
- Tests: each rule; `link.aux` over the real `bus.spi` module reaches cyclic and drives a motor with either aux board; the present tests of `bus.sim` pass unchanged.

### 6. Noise and drift of the IMU sensors

- `imu-noise SCALE [SEED]`: 0 is off and the default, 1 the typical figures of the datasheets, at most 10 (D-65). It applies to every simulated sensor: noise on gyro and accel, a constant gyro offset and a slow bounded drift of it.
- **Figures from the datasheets** (MPU-6050 PS-MPU-6000A-00, BNO055 BST-BNO055-DS000), each cited with its table. Where one gives only a limit, use a stated fraction and say so. If a datasheet can't be opened, mark the figure as an
  assumption in the code and in the PR.
- The value depends on seed, sensor, axis and sample number only, so the same seed gives the same samples whatever the reading pace. With 0 the registers are bit for bit those of today.
- Tests in `test_i2c_sim.cpp`: mean and spread over many samples, the drift's bound, repeatability, both sensors, off.

**After step 6:** the check for T8 above.

### 7. The bench cases on vdev

- **Which board:** `--vdev-board esp32s3|h723` (default `esp32s3`) starts vdev with that profile and gives `bench.board` its adapter, so the capabilities in `needs` choose the cases as on the bench. Pins and pools come from `docs/bench.example.toml`,
  so vdev uses the pins of the documented harness.
- **Bare or attached:** a fixture unplugs all motors and SPI auxes on vdev and does nothing on the bench. Cases that expect a bare board use it. The `vdev` fixture starts with a scenario file for that.
- **The bodies stay the bench's.** Only these may differ on vdev: the loop rate (10 Hz, `VDEV_LOOP_HZ`, until SIM5), the endpoint, and the unplugging. No limit and no assertion gets looser.

  | Case | S3 | H723 |
  |---|---|---|
  | `test_motor_real_no_motor` (S3-10, H7-05) | x | x |
  | `test_motor_pool` (S3-11) | x | |
  | `test_h723_shared_timer` (H7-06) | | x |
  | `test_aux_bus_bench` (S3-15) | x | x |
  | Conformance: one run of all types (S3-17 and the pinless ones) | x | x |
  | The servo case of vdev | x | x |
  | New: `motor_smoke` with the simulated motor attached: polarity, velocity, position, watchdog | x | x |
  | New: `link.aux` on `bus.spi` with an aux motor reaches its target velocity; `spi-unplug` disarms and blocks ARM; `spi-replug` recovers | x | x |
  | IMU, both sensors (below) | x | x |

- `motor_smoke.run_real()` and `aux_bus_bench.run()` accept vdev. The check in `integration.py` that the first refuses it goes, since its reason is gone.
- **`EXPECTED_UNREGISTERED['vdev']` is empty.** Conformance on the H723 profile takes pins and units from the adapter.
- **IMU** (D-66): `imu_smoke.py --modules sim` for both sensors, with recovery and the missing sensor, becomes cases of `test_imu.py` and leaves `integration.py`. Conformance runs `imu.i2c` once for each sensor and runs its action,
  `calibration_apply` or `calibrate_gyro_bias`. For a bare board the reason of the skip becomes "no sensor is attached; the full IMU checks run on vdev". New with `imu-noise 1`: the bias calibration is accepted and brings the mean rate within a limit that follows from the
  noise and the number of samples; the tilt stays within a stated limit; a moving sensor is still refused.
- **CTest:** a fifth part `host-hil-vdev-h723` runs the cases marked for the board. The ledger, `areas.toml`, `list.json` and the other tables that name cases are updated with their tools.

### 8. The parity case

One case, `test_model_parity.py`, with the same expected values for vdev and for the bare boards. It is the answer to "a model agrees with our mistake":

- the `actual_clock_hz` of `bus.spi` for four values of `clock_hz`, at least two of which the board can't reach exactly;
- `EncoderGlitchCapped` for `glitch_ns` 10000: absent on the S3, with the applied length on the H723;
- the stage and driver error of `InitFailed` of `imu.i2c` without a sensor, for both models (vdev: `i2c-unplug`).

The values are worked out from the driver's rules, not copied from vdev's output. Part 2 shows whether the boards agree. It drives only pins of the roles that the bare cases use.

### 9. Docs, record and time

- [vdev README](../../host/vdev/README.md): types, options, scenario actions, models by board, the aux boards, limits. READMEs of `mod_bus`, `i2c_sim`, `module_catalog` (also its number of types: it says 16, the array has 15),
  `host/test/hil`, `host/test/bench`; the vdev lines in `host/CLAUDE.md`, `docs/development.md` and `docs/adding-a-module.md`. Remove what is no longer true.
- `design.md` §9 and the scope of SIM11 and SIM12b, if something came out differently. Notes for SIM5 (which cases run at 10 Hz) and SIM11 (which behaviors now have a vdev case) in their roadmap sections.
- The PR names the time of each `host-hil-vdev` part on Linux and Windows before and after, and the median of the CI run, against [design §13](design.md#13-targets-and-limits).

## Gate

`validate.py quick`, the affected CI jobs, the sanitizer job for `san-host` if the change selects it. No `ci:full`. No new CI job.

If the new cases make the slowest host job more than 3 minutes longer, say so to the user with the times before cutting anything.

## Review

After step 9 and green CI (D-67):

1. A subagent with a fresh context runs `/review-pr` on the PR. Ask it besides: is each rule of a model true to its source, did a body or an assertion get weaker, is there now a second copy of device code?
2. Fix its findings in one commit, `SIM7: fixes from the PR review`, or say in the PR why one is wrong. Wait for CI again.
3. A finding that needs a decision goes to the user.

Then the PR stays a **draft** with the label `ci:affected`, for Part 2.

## Part 2 (the user's PC, `/bench-run`)

No motor, no driver supply, nothing new wired. All bench runs are [unwired runs](../../docs/bench.md#unwired-runs) with the lock held. If the inventory doesn't declare a pin unconnected, ask.

- **B0. Windows, no board.** Build the host, then the five `host-hil-vdev` parts and `host-vdev-models` 10 times in a row (`ctest --repeat until-fail:10`). Pass: no failure.
- **B1. Bare S3.** `hil.py run s3` with the cases that step 7 changed (motor without a motor, motor pool, aux bus, GPIO and pinless conformance, absent IMU) and the parity case. Pass: all pass.
- **B2. Bare H723.** The same with its shared-timer case.
- **B3. Compare and restore.** Where a board disagrees with the parity table, the board is right: fix the model and the table, and rerun the case on both. Log the runs, close the open checks that they prove, restore the boards.

About 15 minutes of bench time (*estimate*, with builds and flashing). Each is a normal image of this branch, whose firmware equals `main`'s.

## Exit criteria

- `EXPECTED_UNREGISTERED` is empty for vdev, and vdev takes `module_catalog`'s list.
- S3-10, S3-11, S3-15, S3-17, H7-05 and H7-06 run on vdev with the bodies of the bench, and the full IMU checks for both sensors on both boards.
- Each rule of a model names its source and has a test that breaks it.
- A layout with `bus.spi`, `link.aux` and an aux motor reaches its target, on both boards.
- With noise off, the sensors' registers are those of before.
- The parity case passes on vdev and on both boards.
- No firmware image changes, no assertion got weaker, and the CI time is within the limits of D-10.
