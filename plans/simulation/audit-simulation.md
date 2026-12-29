# Simulation audit: architecture, fidelity, quality and use

Evidence of [SIM1b](phase-sim1b.md) for the [report](roadmap.md#sim1d--audit-report) of
SIM1d. Pinned to `main` at `b1fb0781`; `hw_tests` T5 and T6 were open then. The row-by-row parity is
in [audit-simulation-parity.md](audit-simulation-parity.md). Hardware tests, their times and their
overlap with vdev are in the [hw_tests audit](../hw_tests/README.md) and aren't repeated.

Labels: **verified** (read in the code or measured here), **inferred** (follows from verified facts),
**hypothesis** (plausible, not checked), **assumption** (from general knowledge, without a source),
**estimate**. Options and recommendations are SIM1d's.

## Short answer

- The portable firmware is simulated well. All 69 portable sources of the shared components
  (16,121 lines) are compiled as production code into the native tests, and most of them into vdev.
- The software tests end where the platform begins. None of the 27 ESP-IDF sources runs without a
  board, nor do 38 of the 61 STM32 sources, the diagnostics reporter, the aux link task or any
  target's own source.
- Two parts of vdev are second implementations of device code, not that code: the command link and
  the diagnostics reporter. Two faults planted in the device's command link passed every software test.
- The register models know some of the hardware's rules of order and waiting, but not all. Three
  faults planted against rules that they don't know passed.
- Time is the PC's. vdev has no simulated clock, so its tests run loops at 10 to 50 Hz, and four native
  cases fail when the PC is busy.
- One native case takes 80 % of the native suite's time on this PC.

## Architecture map

| Part | Lines | What it is | Used by |
|---|---|---|---|
| [vdev](../../host/vdev/README.md) | 2,229 | The production core and modules on the native OS backend, behind vdev's own transport, dispatch, status and diagnostics | Host, GUI, agent and ROS tests, the HIL suite with `--target vdev`, people |
| Native backends (`*/backend/native`) | 2,060 | Threads, timers, files for the KV store, two OTA slots without an image, a guard against allocation and blocking | vdev and the native tests |
| [i2c_sim](../../firmware/components/i2c_sim/README.md) | 906 | Register models of the BNO055 and MPU6050, with motion, reset times and faults | vdev and the native tests |
| `bus.sim` (`mod_bus/src/sim`) | 1,415 | A bus with simulated auxes: the production `LinkSlave`, the F411 update engine over a RAM flash, a model of the STM32 ROM bootloader | vdev and the native tests |
| [mod_mock](../../firmware/components/mod_mock/README.md) | 138 | Actuator, feedback and fusion types; a seeded, tick-based plant | vdev, native tests, and both boards |
| [motor_plant.cpp](../../host/vdev/src/motor_plant.cpp) (then `aux_plant.cpp`) | 114 of vdev's | First-order motor for the simulated aux, on a 1 kHz PC thread | vdev |
| Native fakes (`firmware/test/native/tests/fake_*`) | 921 | Bus master, motor, servo, pin drive, IMU buses | Native tests |
| Aux test support (`aux_controller/test/support`) | 1,126 | Test master, bus, HAL and a second set of motor and servo fakes | Aux and firmware native tests |
| STM32 register shims (`stm32_*shim*`) | 489 | Seven register layouts with hooks; the behavior is in each driver's test | Nine small test programs |

```mermaid
flowchart TB
  subgraph same[Production code in every build]
    core[core and modules] --- proto[protocol, hwcaps, aux common]
  end
  dev[Device: CoreLink, Link, diag reporter, FreeRTOS, drivers] --> core
  vd[vdev: own link, own reporter, native backend, models] --> core
  nt[Native tests: Link and CoreLink on a memory transport, fakes, register shims] --> core
```

*Lines* are all lines of all `.cpp` and header files in the named folders, nested ones too.

Tests by level (**verified**):

| Level | Count | Runs |
|---|---|---|
| Firmware native | 1,050 cases in `native_tests`, 12 allocation cases, 101 driver cases in nine programs | Production code over fakes, models and shims |
| Aux native | 150 `TEST_CASE`s | Aux common, bootloader, runtime's pure parts |
| Host CTest | 37 tests, 15 of them GUI | Most start vdev |
| HIL suite on vdev | 4 CTest parts | The shared case bodies of [R-07](../hw_tests/redundancy-audit.md), plus aux, OTA and servo cases that only vdev has |
| Agent and ROS | `agent-integration`, `test_integration`, four bring-up tests | vdev over a PTY or TCP |

### Compile map

Which production source a software test compiles was read from the compile commands of the three
builds (`firmware/test/native`, `aux_controller/test/native`, `host/superbuild`), with every source
below `firmware/`, `aux_controller/` and `protocol/` on the other side:

```python
# `build`: each of the three build folders; `sources`: every .cpp below the areas of the table
commands = json.loads(subprocess.check_output(['ninja', '-C', build, '-t', 'compdb']))
compiled = {Path(c['file']).resolve() for c in commands}
missing = [s for s in sources if s.resolve() not in compiled]
```

| Area | Compiled: sources, lines | Not compiled: sources, lines |
|---|---|---|
| Portable sources of the shared components | 69, 16,121 | 0 |
| Stand-ins in the components: native backends, `i2c_sim`, `bus.sim`, native reset line | 19, 3,409 | 0 |
| FreeRTOS backends of the components | 1, 217 | 9, 1,009 |
| `platforms/esp_idf` | 0 | 27, 2,652 |
| `platforms/stm32` | 23, 4,412 | 38, 3,904 |
| Main targets | 0 | 17, 2,689 |
| Aux common and bootloader | 11, 2,190 | 0 |
| Aux runtime | 2, 273 | 4, 409 |
| Aux targets | 0 | 17, 2,373 |

Lines are all lines of the `.cpp` files. The four STM32 startup files in assembly aren't counted; no
software test builds them. Compiled doesn't mean run or well tested; it is the upper bound of what a
software test can notice.

## Fidelity

### vdev against the device

**Verified** by reading `host/vdev/src/main.cpp` beside `core_link.cpp` and `diag_reporter.cpp`:

| Topic | Device | vdev |
|---|---|---|
| Command path | Receive callback, queue, `core_cfg` task; a full queue is answered with `Busy/StagingBusy` | One thread; commands run as they arrive, except under the scenario `slow`; `Busy/StagingBusy` only while a reboot waits (l. 439) |
| Commands and a DISARM that overtakes them | Each carries the disarm generation of its arrival and its connection | Under `slow N` a DISARM overtakes delayed commands (l. 407). They then run with neither (l. 478), so the core takes the generation of that moment, and a late ARM isn't refused with `DisarmRaced` (**inferred**, not run) |
| Status | Assembled in `core_link.cpp` | The same fields assembled again (l. 708); CPU load is always 255 |
| Diagnostics | `DiagReporter`: latched, record and counter messages, with flags and retries | Written again (l. 734 to 810); flags always 0 |
| Service period | `core_cfg` runs every 1 ms and polls the queue | 5 ms timer |
| Time answers | `registerTimeResponder` in `link.cpp` | Its own handler (l. 422) on the shared codecs |
| I2C errors | The platform's own codes | ESP-IDF's codes, with the H723 profile too |
| I2C transfer | Takes bus time | Returns at once, with a fixed 33 µs offset |
| Aux exchange (`bus.sim`) | Ends one or more ticks later | Has ended when `start()` returns; 50 µs of modelled processing |
| Aux HAL | `SeamHal` over the drivers | `SimHal` in `bus_sim.cpp`; the simulated board is S3-like, also when it plays the F411's update |
| Servo timer | LEDC on the S3, TIM on the H723 | A copy of the LEDC pool's rules for both |
| OTA | An image runs | The slot's identity changes |

### Fault probes

Seven local edits, applied together in one build and reverted with `git restore`; none was
committed. All native programs ran, and `host-link`, `host-integration` and the four
`host-hil-vdev-*` parts. A probe shows whether today's tests notice one fault; it isn't the evidence
that D-5 asks for.

| Probe | Edit | Native | vdev |
|---|---|---|---|
| PR-1 | SPI H7 master writes the clock mode (`CFG2`) after enabling the unit instead of before | **passes** | not compiled |
| PR-2 | I2C v2 master drops the three register reads that keep PE cleared long enough (RM0468, cited in the code) | **passes** | not compiled |
| PR-3 | The STM32 encoder starts without letting its inputs settle | **passes** | not compiled |
| PR-4 | `CoreLink` doesn't answer a command that a full queue refuses | **passes** | not compiled |
| PR-5 | `CoreLink`'s status loses the flag for unsaved changes | **passes** | not compiled |
| PR-6 | BNO055 waits 5 ms instead of 19 ms after switching to CONFIG | 10 cases fail | `host-integration` fails |
| PR-7 | MPU6050 waits 10 ms instead of 100 ms after its reset | 2 cases fail | no failure seen, but `host-integration` had stopped at PR-6. Nothing in vdev reads the model's count of early transfers |

The contrast is the point: the sensor models hold the datasheet's times as rules, so a broken wait
fails. The driver tests know rules too, such as the order of chip select, wait and start on the SPI
or the flags that the I2C master has to serve. The three rules behind PR-1 to PR-3 aren't among them:
`CFG2` is a plain word in the SPI shim, the I2C model doesn't time how long PE stays clear, and the
timer model's counter never moves. That these three faults would fail on a board is **inferred** from
the comments and reference manual notes in the drivers.

**Correction (SIM13):** PR-2 may be harmless. RM0468 §52.4.6 asks for one check of PE between clearing and setting it, and the probe
left the read of `CR1 | PE` there. The catalog plants a fault without any read instead (D-74).

### Clocks, scheduling and seeds

- vdev uses the PC's steady clock and threads. Native tests can also step a loop by hand and skip
  time (`setManualScheduling`, `runManualTask`, `skipTime`); vdev has no such mode. **Verified.**
- The safety monitor disarms after three missed periods plus 5 ms, so tests that stay armed for
  seconds run every loop at 10 Hz and the test generator at 50 Hz
  ([vdev README](../../host/vdev/README.md#desktop-timing)). Rates that boards use (100 Hz to 1 kHz)
  are checked in vdev only for short stretches. **Verified** for the rates; the last part is
  **inferred**.
- The mock plant is seeded and counts ticks: repeatable. The aux plant integrates the time that the
  PC let pass: not repeatable. `bus.sim`'s loss is an accumulator: repeatable. **Verified.**
- FreeRTOS effects have no counterpart: 10 ms ticks (the native backend uses 1 ms), priorities, core
  affinity, stack use, calls from interrupts. **Verified.**

## Times and reproducibility

### CI

Source: the last 200 `ci.yml` runs, 2026-12-26 12:04 to 2026-12-28 13:20 UTC; 120 of them ended in
success or failure. Runs and jobs come from `gh run list --workflow ci.yml --limit 200` and
`gh api repos/<repo>/actions/runs/<id>/jobs`, logs from `gh api .../actions/jobs/<id>/logs`. Job times
are `completed_at` minus `started_at` of successful jobs. Test times are the seconds of the lines
`Test #n: <name> ... Passed`, and failures the same lines with `***Failed`. The p90 is the value at
position `0.9 n` of the sorted list.

| Job | Median | p90 | n |
|---|---|---|---|
| Host Windows tests | 570 s | 855 s | 65 |
| Host Linux tests | 405 s | 587 s | 88 |
| Native unit tests | 155 s | 207 s | 120 |

The host CTest run takes 213 s of the Linux job and 219 s of the Windows job (medians). Its groups:

| Group | Linux, sum of medians | Windows | Longest |
|---|---|---|---|
| GUI | 312 s | 328 s | `gui-backend` 130 s, 139 s |
| Host integration, mostly on vdev (`host-integration`, `-link`, `-async`, `-config-*`, `-cli-*`, `-model`, `-planning`) | 258 s | 173 s | `host-integration` 116 s, 111 s |
| HIL suite on vdev | 155 s | 174 s | `-aux` 51 s, 53 s |
| Without vdev (`host-unit`, `-concurrency`, `-bench-lib`, `-hil-harness-unit`, script tests) | 51 s | 74 s | `host-unit` 32 s, 43 s |
| Native programs (own job) | 115 s | – | `native_tests` 92 s |

The groups run beside each other, so their sums exceed the CTest time. Against D-10 (about 10 minutes
today, up to 5 more): the Windows host job sets the length of a run. New work there costs run time
once it lengthens the CTest part or the build; the native job has about 400 s of room at the
median before it becomes the longest. **Inferred** from the medians.

Failed jobs in the same window: native 0 of 120; Linux host 5 of 93; Windows host 3 of 68. One of the
Linux jobs stopped at a `qmllint` error in the build. The other seven failed in a test:

| Test | Failures | Cause as far as the log shows |
|---|---|---|
| `host-bench-lib` | 3, Linux, three runs | Not separated: a branch under development or a race. One log shows an ARM refused with detail 42 |
| `host-cli-commands` | 1, Linux | `testgen-start` refused with detail 46 after a disarm |
| `host-hil-vdev-aux` | 1, Windows, on `main` | Timeout waiting for the other aux; vdev had missed its tick for 84 to 100 ms. PC load, **inferred** |
| `gui-tune` | 1, Windows | Not read |
| Three offline bench scripts | 1 run, Windows | Failed together; probably the branch's change (**hypothesis**) |

CTest retries nothing; `validate.py` repeats only a compiler crash. **Verified.**

### This PC

Windows 11, 8 cores and 16 threads, MinGW, CMake's empty build type (no optimization). The CPU was at
19 to 39 % during the idle runs.

| Measurement | Result |
|---|---|
| `native_tests` case by case (`--duration=true`), four parts side by side | 1,050 cases, 160.7 s in total |
| `mpu6050: the stall sweep ...` alone | **128.0 s, 79.7 %** |
| The next nine cases | 18 s |
| Cases of 0.1 s or more | 50 |
| All native programs without the sweep, side by side | 18 s |

The sweep steps the driver through about 2,000 combinations on a simulated clock. It uses no real
time and is repeatable, so its cost is computing. That it also dominates the 92 s in CI is
**inferred**.

Repeated runs of 12 test files that use threads or real time (`test_core_os`,
`test_core_groups`, `test_core_aux_update`, `test_core_commands`, `test_core_testgen`,
`test_core_sources`, `test_core_safety`, `test_aux_link_module`, `test_aux_types_module`, `test_firmware_link`, `test_configurable_loops`, `test_imu_modules`). Each run
is `native_tests --source-file=*<file>.cpp`; four run at once for 30 s. "Loaded" adds 14 Python
processes that only spin:

| | Runs | Failed |
|---|---|---|
| Idle | 186 | 0 |
| Loaded | 74 | 5: `test_core_testgen` 3 of 8, `test_imu_modules` 2 of 6 |

The four cases alone (`--test-case=<name>`), one process each at a time, loaded, for 25 s:

| Case | Runs | Failed | How |
|---|---|---|---|
| `Testgen terminal event cannot be replaced by a concurrent restart` ([#439](https://github.com/drivelinkorg/drivelink_v2/issues/439)) | 34 | 17 | Always `start refused`, never a wrong terminal event |
| `IMU calibration torn and failed SAVE ...` | 28 | 6 | An action isn't accepted |
| `IMU REVERT restores staged calibration ...` | 49 | 6 | An action isn't accepted |
| `IMU calibration actions persist ...` | 47 | 4 | An action isn't accepted |

`start()` and `runAction()` withdraw a request that the loop hasn't taken within the staging timeout.
The [test rules](../../firmware/test/CLAUDE.md) allow a helper to retry that answer; these cases
don't. So #439 looks like a fault of the test, not of the test generator (**inferred**; the status
detail isn't printed).

The HIL suite on vdev, its four parts side by side (`--target vdev`, 15 cases):

| Part | Idle | With 14 spinning processes |
|---|---|---|
| `aux` | 55 s, passed | 105 s, **`test_aux_vdev` failed**: the command watchdog disarmed vdev before the test's own fault |
| `motor` | 39 s, passed | 83 s, passed |
| `signals` | 50 s, passed | 137 s, passed |
| `core` | 50 s, passed | stopped at 150 s, no failure until then |
| Longest pause of the serving thread | 12 ms | 70 ms |

One loaded run shows that the suite depends on the PC's load, but not how often it fails.

## Quality

**What works well (verified).**

- One core, unchanged, below every test level. The `layers` check keeps hardware out of it.
- Sensor models shared by native tests and vdev, with datasheet times as rules.
- The aux side runs its real slave, watchdog, closed loop and update engine in vdev.
- The real-time guard finds allocation and blocking that the device build can't.
- Scenario controls exist for lost replies, stalls, I2C faults and sensor resets.
- Each STM32 driver with a register shim has a small test program of its own; in CI each takes 0.01 s
  or less.

**Redundancy.**

| Same behavior | Copies |
|---|---|
| Command link, status and events | `core_link.cpp`; vdev's `Server` and `Peer` |
| Time responder | `link.cpp`; vdev's `receive` |
| Diagnostics reporter | `diag_reporter.cpp`; vdev's `sendLatchedDiag`, `sendRecordedDiag`, `sendCounterDeltas` |
| Motor and servo seams | ESP-IDF, STM32, native fake, aux fake, vdev's servo model |
| Aux HAL | `SeamHal`; `SimHal`; `fake_hal` in the aux tests |
| I2C bus with a BNO055 behind it | `i2c_sim` through vdev's master; `fake_bus_master`; `fake_imu_bus` |
| Register shims | Seven layouts, partly of the same peripherals. code_duplication/D-58 keeps the drivers themselves apart on purpose |

**Seams.** The hardware seams (`mod_motor::hw`, `mod_servo::hw`, `bus_master`, `pin_drive::set`,
`core_os`) are narrow and replaced at link time. Two edges have no seam: vdev links neither `Link`
nor `CoreLink`, although both already run natively on a memory transport; and the ESP-IDF drivers call
the SDK directly, so nothing can stand in below them. Tests and vdev are outside the `layers` check.

## Extension on paper

What each addition costs the simulation. What follows from this repo's includes and seams is
**inferred**. Properties of the chips are an **assumption**: no datasheet was checked, and none of
these parts is planned (D-12).

| | STM32G474 as main | ESP32-C6 as aux | RP2350 as main and aux | SPI IMU as module |
|---|---|---|---|---|
| Portable code | Unchanged | Unchanged | Unchanged | New model class in `mod_imu_*`; the publisher and samples are reusable |
| Board data | MCU, board and pools in `hwcaps`; a main profile then works in vdev through `--board` | MCU and aux boards | The same for both roles | A chip select and bus reference in the definition |
| vdev | Image name, PSRAM and device ID size are chosen by MCU kind in `main.cpp` (l. 1422 to 1430); the servo model stays an LEDC | `bus.sim` always plays its one S3-like board | Both of the left | **Blocked first by `bus.spi`**, which vdev lacks |
| Drivers that carry over | `gpio`, `tim`, `iwdg`, `core_os` through `stm32_device.h`; `i2c_v2` and `usart` include the H7 header directly | All ESP-IDF folders, by the SDK | None | The bus: `SpiMaster` carries aux exchanges and ROM transfers, no register access |
| New drivers | SPI, internal flash, KV without external NOR, USB, clocks | Slave drivers may differ | A whole platform: OS backend, timers, PIO or PWM, flash, USB, slaves | A register client for SPI, beside `I2cRegisterClient` |
| New shims or models | A G4 register layout for each driver test | None exist to extend (SF-02) | A shim set of its own | An SPI device interface: `i2c_sim::Device` knows registers, which fits, but its bus is I2C |
| What software tests would show | Drivers as far as their shims | The common aux code only | The common code only | The model fully in native tests; vdev only after `bus.spi` |
| Bench load | High | High | Highest | Medium: the bus, then the sensor |

The pattern (**inferred**): a new module costs the simulation little where its bus exists in vdev, and
a new MCU gets its portable part for free but starts with no software test of its platform.

## Use by agents and on the PC

Tried on this PC with both board profiles (**verified**):

| Step | Result |
|---|---|
| Start | `READY` after 0.04 s with `--port 0`; state in any folder, so many instances can run |
| Commands | `info`, `types`, `status` in 0.02 to 0.03 s each |
| Scenario | Works through a file with a sequence number, polled every 100 ms. **An unknown action is acknowledged like a valid one** (`SCENARIO 1 nonsense`), against the README's "each accepted line" |
| `task-stats` | Loops only; stack 0, core and priority `-2`; no other task |
| Results | JSON from the CLI; `.stats` file for counters; the last 40 stderr lines in the Python helper |
| `dev.py vdev`, VS Code task | One instance on port 8765 with one shared state; `--board`, scenarios and test options aren't reachable |
| Debugging | `launch.json` has two JTAG entries, none for vdev or a native test |
| Replay | No recording of a session that could be run again |

Python tests get a good helper (`host/test/bench/vdev.py`: own state, acknowledged scenarios). An
agent outside a test has to read the README and handle the file itself.

## Findings

| ID | Finding | Label | Effect on the bench | Points at |
|---|---|---|---|---|
| SF-01 | vdev has its own command link, time responder and diagnostics reporter. A command that it delays runs without the disarm generation and connection that the device passes on. The device's `diag_reporter.cpp` has no software test, and `CoreLink` one case, though it already runs natively | verified, PR-4, PR-5; effect on a late ARM inferred | Each change there needs a board; HIL cases on vdev test the copy | `host/vdev/src/main.cpp:404`, `:478`, `:708`, `:734`; `test_core_safety.cpp:446`, [#546](https://github.com/drivelinkorg/drivelink_v2/issues/546) |
| SF-02 | No ESP-IDF platform source runs in software (27 sources, 2,652 lines), nor does an aux target's or main target's own source | verified | Every S3 driver or startup change is found by the board only | [Compile map](#compile-map) |
| SF-03 | vdev lacks `actuator.pwm_dir`, `feedback.quadrature` and `bus.spi` | verified | The real motor modules and a layout with an SPI bus can't be tried end to end without a board | `motor_hw_sim.cpp`; `EXPECTED_UNREGISTERED` in `_conformance.py` |
| SF-04 | Models follow the S3 whatever board is chosen: LEDC rules, ESP-IDF error codes, one S3-like aux | verified | The H723 profile tests pins, identity and link, not H723 behavior | `servo_hw_sim.cpp:1`, `i2c_master_sim.cpp`, `bus_sim.cpp:93` |
| SF-05 | Exchanges end at once in vdev, and the aux's link task runs nowhere in software. Late and pending replies are covered only natively, with an adapter | verified | Timing of main against aux is left to the wired pairs | `bus_sim.cpp:562`, `engine.cpp:499`, `link_runner.cpp` |
| SF-06 | vdev has no simulated clock; armed tests run at 10 to 50 Hz, and FreeRTOS effects have no counterpart | verified | Loop timing, stack and scheduling stay bench cases | [Clocks](#clocks-scheduling-and-seeds) |
| SF-07 | The register models know only part of the hardware's rules of order and waiting; faults against three unknown ones pass | verified for PR-1 to PR-3; that more rules are missing is inferred | Faults of this kind in STM32 drivers reach the board | `stm32_spi_shim`, `stm32_i2c_shim`, `stm32_tim_shim` |
| SF-08 | 38 of 61 STM32 platform sources aren't compiled in a software test, among them the glue that joins tested drivers to the modules (`bus_master`, `motor_hw`, `servo_hw`: 607 lines) and `usb_cdc.cpp` (566) | verified | A tested driver can still be wired wrongly | [Parity](audit-simulation-parity.md#stm32-platform-folders) |
| SF-09 | Four native cases fail on a busy PC because they don't retry a withdrawn request | verified; cause inferred | None directly; false failures cost trust and reruns | [This PC](#this-pc), [#439](https://github.com/drivelinkorg/drivelink_v2/issues/439), [#544](https://github.com/drivelinkorg/drivelink_v2/issues/544) |
| SF-10 | vdev's tests depend on the PC's load: one of the four HIL parts failed in a loaded run here, and one of the 7 test failures in 161 host jobs in CI fits the same cause. The causes of the other 6 aren't established | verified count; cause inferred | Moving a case to vdev brings it into this risk | [CI](#ci), [This PC](#this-pc) |
| SF-11 | One case takes 80 % of the native suite on this PC | verified | None; it slows agents, and takes up room for new native tests | `test_imu_mpu6050.cpp`, "the stall sweep", [#545](https://github.com/drivelinkorg/drivelink_v2/issues/545) |
| SF-12 | vdev confirms an unknown scenario action, and a known one whose arguments it rejects | verified | A mistyped fault makes a test pass without the fault | `host/vdev/src/main.cpp:598`, `:618`, [#542](https://github.com/drivelinkorg/drivelink_v2/issues/542) |
| SF-13 | Scenarios need a polled file; `dev.py vdev` offers neither board nor scenarios; no debug entry for vdev or native tests; no replay | verified | People and agents turn to the board for a fault that vdev could show | [Use](#use-by-agents-and-on-the-pc) |
| SF-14 | vdev injects lost requests and replies, stalls and delays, failed writes, moved PTY wires, I2C NACK, timeout, unplug and held line, sensor resets, aux loss and presence, and noise on `feedback.mock`. It has no corrupted or short frame, no late aux exchange, and no noise or drift in the I2C sensors or the aux plant | verified for vdev; native fakes weren't listed | Link robustness is judged on the wired pairs | [vdev README](../../host/vdev/README.md#scenario-controls), `bus_sim.cpp` |
| SF-15 | The same behavior has up to five stand-ins, and a new MCU or bus needs several of them again | verified count; cost inferred | Slows software coverage of new parts, so they start on the bench | [Quality](#quality) |
| SF-16 | A new MCU family starts with no software test of its platform; a new module is cheap only on a bus that vdev has | inferred; chip properties are an assumption | New parts add bench work first | [Extension](#extension-on-paper) |

### Assumptions, limits and opportunities

- **Assumed:** the compile map stands for "can be noticed"; the probes stand for their kind of fault.
- **Not measured:** the GUI programs weren't built here, so their numbers are CI's; code coverage by
  line; whether PR-1 to PR-3 fail on a board.
- **Limits of any simulation here:** electrical behavior, real flash wear and power loss, panic and
  watchdog resets, exact MCU timing.
- **Opportunities for SIM1d to weigh, without a recommendation:** `Link`, `CoreLink` and the reporter
  could run natively and perhaps in vdev (SF-01); the shims could hold rules as the sensor models
  do, for more rules than today (SF-07); the seams of SF-03 already exist; manual scheduling exists natively but not in vdev (SF-06).
