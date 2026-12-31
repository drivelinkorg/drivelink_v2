# Audit part 1 — Hardware tests, history and baselines

Evidence document of SIM1a ([roadmap](roadmap.md#sim1a--hardware-tests-history-and-baselines),
[plan](phase-sim1a.md)). It describes `main` at `b1fb0781` (2026-12-28). SIM1d draws the
conclusions; this file proposes no change to a test or to a bench rule.

- Case IDs (`S3-`, `H7-`, `AX-`, `BX-`, `GU-`, `AG-`, `RO-`) are from the
  [inventory](../hw_tests/test-inventory.md), `R-` from the
  [redundancy audit](../hw_tests/redundancy-audit.md), `HD-` are the defects of [section 6](#6-defects-that-hardware-found).
- Labels ([design §6](design.md#labels)): *verified*, *documentation-only*, *inferred*, *hypothesis*,
  *estimate*. Counts come from the scripts in the [appendix](#appendix-scripts) and are verified. Classes
  are judgments: their confidence stands beside them.

## 1. Results in short

1. **10 of 53 firmware PRs (19 %) were merged with the statement that they need no bench run.** In 31
   the bench ran, in 12 it was deferred or skipped.
2. **Today's selection rule leaves no firmware PR without a bench run.** `tools/hil.py` selects a suite
   for each of the 53, and for 51 of them on both mains. Its case filter narrowed none of them.
3. **33 of the 53 PRs touch a file on the boot, update and safety list**, so D-15 keeps their bench run
   whatever the simulation can do. With this list and this mix of PRs, at most 20 of 53 (38 %) could go
   without one. The list is as important for the goal as the simulation (section 3).
4. **Of the 98 hardware cases, 44 could be reduced and 4 replaced by software.** 2 more repeat another
   hardware case. 48 need hardware. None of the reduced or replaced ones meets the evidence bar yet: no
   fault proof exists.
5. **Hardware showed 29 product defects or unexplained failures since 2026-11.** Software could have
   caught 7, partly 2, and perhaps 4 more by running the real image. 12 needed hardware, 4 are unexplained.
6. **They came from bring-up and wired aux runs, not from repeated runner suites on the S3.** Its 94 runs
   in three weeks (18.7 h, 7 of them fixture runs) led to one confirmed firmware defect (HD-23) and
   one unexplained failure (HD-27).
7. **18 of the 31 bench runs for PRs found nothing in the product.** 4 more met something unexplained.

## 2. Inventory update

What changed between `d5d388d0`, the state of the inventory, and `b1fb0781`. Everything else in the
inventory still holds.

| Change | Source | Effect on the audit |
|---|---|---|
| Aux bench locks, inventory defaults and bench rules | T1, [PR 515](https://github.com/drivelinkorg/drivelink_v2/pull/515) | None on the cases |
| Causes of unstable cases: `link_loss.py`, `motor_smoke --boots`, a second try of the rate search, H723 reboot after an OTA confirm, `hil.py reruns` | T2, [PR 516](https://github.com/drivelinkorg/drivelink_v2/pull/516) | H7-03 no longer runs in the boot that confirmed an update |
| Board adapter `host/test/bench/boards.py`, `needs=` capabilities, coverage ledger `host/test/hil/coverage.toml` | T4, [PR 529](https://github.com/drivelinkorg/drivelink_v2/pull/529) | No bench case was added to a board. The ledger names the gaps: the S3 lacks 11 shared IDs, the H723 lacks 29 |
| Shared fixture checks `_fixture_checks.py` | X9b, [PR 503](https://github.com/drivelinkorg/drivelink_v2/pull/503) | R-03 is partly done; the open check `s3-fixture-suite` is closed |
| ARM and ACK_FAULT wait out the monitor's sweep | [PR 530](https://github.com/drivelinkorg/drivelink_v2/pull/530) | New open check `arm-stop-gate` |
| Reconnect window of the host for a large H723 update | [PR 532](https://github.com/drivelinkorg/drivelink_v2/pull/532) | Fixes HD-09 |
| Aux recovery smoke | [PR 537](https://github.com/drivelinkorg/drivelink_v2/pull/537) | None on the bench cases |

- **Open checks:** still 51 files, one closed and one new.
- **Coming, not classed:** T3 (PR 520), T5 (PR 535) and T6 (PR 536) are open drafts. T5 brings the safety
  cases `HIL-SAFE-MODE`, `HIL-SAFETY`, `HIL-SAFETY-BENCH` and `HIL-WATCHDOG` to the H723. They get
  the classes of S3-23, S3-04, S3-24 and S3-25.

## 3. Boot, update and safety

By file, as D-18 and D-19 say. The user confirms the list in SIM1d. The exact patterns are the area
`BUS` in the [appendix](#areaspy): 185 files that select a hardware case.

### Paths

| Part | Files | Why they count |
|---|---|---|
| Core, safety | `core/src/safety.cpp`, `loop.cpp`, `core.cpp`; `arm_state.hpp`, `connection_guard.hpp`; `core_link.cpp` (FreeRTOS) | Arm, disarm, stop gate, monitor, heartbeat, the DISARM path that bypasses the queue |
| Core, commands | `command_service.cpp`, `command_system.cpp` | `fastDisarm()`, the ARM queue and its generations, ARM and DISARM |
| Core, boot | `boot.cpp`, `safe_mode.hpp`, `link_service.cpp` | Boot order, safe mode, the link trial that disarms when it expires |
| Core, update | `ota_service.cpp`, `aux_update_service.cpp` | Update transactions |
| Update library | `firmware/components/fw_update/` | Journal, install, rollback |
| OS layer | `boot_info.hpp`, `ota.hpp`, `periodic_task.hpp` and its FreeRTOS part; ESP-IDF `core_os_idf`, `ota_idf`, `periodic_task_idf`, `system_diagnostics_idf` | Reset reason, OTA backend, watchdog of the loops, crash record |
| STM32 | `boot/`, `flash/`, `nor/`, `octospi/`, `iwdg/`, `cortex_m/`; `rom_jump`, `fault_handlers`, `sram_retention`; core_os `watchdog`, `ota_stm32`, `core_os_stm32`, `crash_report_check`, `periodic_task_stm32`, `timer_service` | Loader policy, handoff, both flashes that the loader installs through, watchdog, crash record |
| S3 target | `main.cpp`, `app_descriptor.cpp`, `partitions.csv`, `sdkconfig*` | App start, slots, rollback and watchdog settings |
| H723 target | `bootloader/`, `app/`, `linker/`, `memory_map*`, `startup_init`, `platform_hooks`, `app_descriptor`, `m7b_bench` | Loader, startup, memory layout, the startup tests |
| Cutoff on the main | `pwm_dir.cpp`, `servo_pwm.cpp` and their shared logic; `mod_aux_link` engine, module, `aux_controller`, `update_driver`, `rom_driver` | Forced outputs and park; LinkLost and its disarm; aux update and ROM recovery |
| Cutoff on the aux | aux common `watchdog`, `channel_bank`, `link_slave`, `program_handler`; runtime `link_runner`, `watchdog_handover` and the platform adapters | Command watchdog, fallback of the outputs, programming, feeding the hardware watchdog |
| Aux boot | `aux_controller/bootloader/`; F411 `boot_main`, startup files, `shared_region`, `faults`, `main.cpp`, linker, memory map; S3 `app_main.cpp` | Bootloader, handoff, app start |

**Left out on purpose:** PWM, timer, GPIO and encoder drivers (D-19); the test generator, which only
stops its own command on a DISARM; `lfs_kv` and the key-value stores; the wire definitions of
OTA and aux updates in `protocol/`.

**Open for the user:** `firmware/components/diag/`. It holds the table that tells the core which active error
disarms or blocks ARM, but D-18 speaks of core files only. It isn't on the list.

### What the list costs

| Counted | PRs of 53 |
|---|---|
| Touch at least one listed file | 33 |
| The same without the two `command_*` files and `core.hpp` | 33 |
| The same without the `main.cpp` files of the targets | 30 |
| The same without `command_*`, `core.hpp`, `main.cpp`, `link_service`, `clock_plan.hpp`, `m7b_bench`, `sdkconfig*` and build files | 28 |
| The same, also without aux code | 27 |

- Dropping single files hardly helps: a PR that touches this code usually touches several files.
- Most often touched: the H723 `app/main.cpp` (11 PRs), `command_service.cpp` (9), `core.hpp` (8).
- **Question for SIM1d:** a rule by file counts a refactoring, a pure rename or a new line in
  `main.cpp` like a change of the disarm path. Whether a proof such as equal object code (used in PRs
  341, 475 and 500) may stand for the bench run is for the user to decide.

### Cases

S3-04, S3-22 to S3-26, S3-F5, S3-F6, S3-F9; H7-F6, H7-F7, H7-R1 to H7-R7; AX-04, AX-09 to AX-12,
AX-16 to AX-19; BX-04, BX-09 to BX-11. In H7-F1 to H7-F9 the order is that of the inventory: F6 is
disarm, F7 the command watchdog.

Open checks: `arm-stop-gate`, `f411-recovery-wired-boot0`, `h723-blank-nor-and-iwdg`,
`h723-install-power-cut`, `h723-loader-hardware`, `h723-loader-pairing`, `h723-loop-starvation`,
`h723-runner-recovery`, `s3-interrupted-runs`, `motor-smoke-stall`.

None of them is classed Replace. Reduce means here what D-15 says: the case leaves the bench part of
PRs in *other* areas once it meets the evidence bar.

## 4. Classes

**Reasons for Keep** (design §6), each with evidence in the row:

| Code | Reason |
|---|---|
| SIL | Silicon or peripheral behavior |
| TIM | Real timing |
| ELE | Electrical or wiring |
| FLA | Flash and power loss |
| SDK | Generated code or SDK |
| PHY | Physical plant or sensor |
| PER | A person's judgment |

"vdev limits" is the list of what [vdev can't do](../../host/vdev/README.md#limits). *Lacks* says what
software misses today to take the case, or its larger part, over. ⚑ marks boot, update and safety.

### S3 main, bare board

| ID | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| S3-01 | Reduce | high | The same body runs on vdev (R-07). Real storage and reboot stay | Fault proof |
| S3-02 | Replace | medium | Protocol answers come from code that vdev runs | The raw smoke needs a serial port; vdev's PTY exists on Linux only |
| S3-03 | Reduce | high | Frames, layout and save logic run on vdev; S3-01 covers much of it (R-08) | As S3-02 |
| S3-04 ⚑ | Reduce | medium | Native and vdev tests reach more states; the board shows state only, the fixture shows the pin (R-10) | As S3-02; fault proof |
| S3-05 | Reduce | medium | Source logic is shared. Link timing with 16 values is real | A model of the link rate |
| S3-06 | Replace | high | Same body on vdev. S3-16 covers storage of a value (R-07) | Fault proof |
| S3-07 | Reduce | medium | Same body on vdev. Buffer memory and rate are the target's | Fault proof; the vdev test rate is 10 Hz |
| S3-08 | Reduce | medium | As S3-07 | As S3-07 |
| S3-09 | Reduce | low | Same body on vdev, but its failures on fresh boots are unexplained (HD-27). It can't move before that | Cause of HD-27 |
| S3-10 | Reduce | medium | Force, cap and command timeout are module logic; the fixture measures the pins | `actuator.pwm_dir` and `feedback.quadrature` on vdev, over a simulated MCPWM and PCNT |
| S3-11 | Reduce | medium | Which units a layout may take is decided by the `hwcaps` checker. That the drivers open all of them is real | As S3-10 |
| S3-12 | Reduce | medium | `servo_pwm` runs on vdev over a simulated LEDC. Two reruns were a host timing problem ([#493](https://github.com/drivelinkorg/drivelink_v2/issues/493)) | Fault proof |
| S3-13 | Reduce | medium | As S3-11, with the simulated LEDC | Fault proof |
| S3-14 | Reduce | medium | `i2c_sim` gives NACK, timeout and unplug to the real modules | Timing of the ESP-IDF driver with open lines |
| S3-15 | Reduce | medium | Bus creation without a peer: the engine runs on vdev | `bus.spi` on vdev |
| S3-16 | Reduce | high | Same body on vdev. Storage faults showed only on hardware (HD-12, H723), so the storage part stays | Fault proof per behavior |
| S3-17 | Reduce | medium | As S3-16, for the GPIO types | As S3-10, and `bus.spi` |
| S3-18 | Replace | high | A repeat: on the bench it is contained in S3-19 (R-01), a hardware case. vdev keeps the body | – |
| S3-19 | Keep | medium | **SDK.** Stack use of Xtensa code with ESP-IDF. The margin is small: 1,196 B free in `diag`, floor 1,024 B ([PR 495](https://github.com/drivelinkorg/drivelink_v2/pull/495)). HD-06 is the same kind of defect on an S3 aux; this case itself has found none | Reconsider if SIM1c runs the real image |
| S3-20 | Reduce | medium | Trial, confirm and revert run on vdev. The real change of the UART rate stays | A link that depends on the rate |
| S3-21 | Keep | high | **TIM.** Drift and jitter of a real crystal and link; a 22 s run failed twice (R-05) | – |
| S3-22 ⚑ | Keep | high | **FLA.** Real slots, flash and reset (vdev limits). The logic has a simulated twin | – |
| S3-23 ⚑ | Keep | medium | **SIL.** The counter must survive real resets; vdev counts simulated ones | Reconsider if SIM1c runs the real image |
| S3-24 ⚑ | Reduce | medium | The monitor's disarm runs on vdev with BenchStall. S3-26 keeps the real stall | As S3-02 |
| S3-25 ⚑ | Keep | high | **SIL.** Task watchdog reset and panic record (vdev limits) | – |
| S3-26 ⚑ | Keep | high | **TIM.** Starvation on two real cores; led to HD-23, which vdev missed with the same body | – |
| S3-27 | Reduce | medium | Stack floor of an image that is never shipped; S3-19 stays (R-16) | – |
| S3-28 | Reduce | low | Framing, CRC and resync are native tests; 352 passes, no failure. Which of the 22 can fail on hardware alone is open (R-06) | A model of the UART FIFO |

### S3 main, fixture

| ID | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| S3-F1 | Keep | high | **ELE.** Proves the instrument and its wires before the other cases | – |
| S3-F2 | Keep | high | **SIL.** The only measurement of the pin (R-10, R-11) | – |
| S3-F3 | Keep | high | **SIL.** As S3-F2, for LEDC | – |
| S3-F4 | Keep | high | **TIM.** Order of DIR and PWM at the pin | – |
| S3-F5 ⚑ | Keep | high | **TIM.** Only the fixture proves that the output stops (R-10) | – |
| S3-F6 ⚑ | Keep | high | **TIM.** As S3-F5 | – |
| S3-F7 | Keep | high | **SIL.** Counting and glitch filter of PCNT | – |
| S3-F8 | Keep | high | **TIM.** Clock against an independent reference | – |
| S3-F9 ⚑ | Keep | high | **SIL.** Output during a stall and a real reset (vdev limits) | – |

### H723 main

| ID | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| H7-01 | Keep | medium | **SIL.** USB device controller. Costs under 1 s | – |
| H7-02 | Keep | high | **TIM.** As S3-21. Whether two runs of 180 s are needed is R-05 | – |
| H7-03 | Keep | medium | **SDK.** Stack use on the target; HD-13 left `main` 840 B, under the floor, in a UART run. This case itself has only shown marks that moved with new code | Reconsider if SIM1c runs the real image |
| H7-04 | Reduce | high | Same body on vdev with the H723 profile. The storage part stays: HD-12 | Fault proof per behavior |
| H7-05 | Reduce | medium | Module logic as S3-10. The encoder's count at start stays: HD-11 passed the register shim | TIM model that reacts to its pins |
| H7-06 | Reduce | medium | Sharing, conflicts and refusals are logic with native tests on the TIM shim. HD-12 showed in its SAVE: that storage part stays in H7-04 | Fault proof |
| H7-F1 | Keep | high | **ELE.** As S3-F1 | – |
| H7-F2 | Keep | high | **SIL.** As S3-F2, for TIM | – |
| H7-F3 | Keep | high | **SIL.** As S3-F3 | – |
| H7-F4 | Keep | high | **SIL.** Two outputs of one timer at the pins | – |
| H7-F5 | Keep | high | **TIM.** As S3-F4 | – |
| H7-F6 ⚑ | Keep | high | **TIM.** As S3-F5 | – |
| H7-F7 ⚑ | Keep | high | **TIM.** As S3-F6 | – |
| H7-F8 | Keep | high | **SIL.** Encoder mode and filter of TIM | – |
| H7-F9 | Keep | high | **TIM.** As S3-F8 | – |
| H7-R1 ⚑ | Keep | high | **ELE.** Proves reset and LED reading for the cases after it | – |
| H7-R2 ⚑ | Reduce | medium | The update engine has native tests with cuts. One real interruption instead of three stays | Fault proof; a cut after each step for the H723 store |
| H7-R3 ⚑ | Reduce | medium | Decision and copy are native-tested loader code | As H7-R2 |
| H7-R4 ⚑ | Reduce | medium | As H7-R2. HD-10 showed here once; one real interruption with its NOR access stays | As H7-R2; a late poll in the NOR test |
| H7-R5 ⚑ | Keep | high | **SIL.** ROM DFU and the double NRST | – |
| H7-R6 ⚑ | Keep | high | **SIL.** Fault and watchdog holds of the loader | – |
| H7-R7 ⚑ | Keep | high | **FLA.** Install time of real flash; showed HD-09 | – |

### Wired aux

Both transports and all mains and auxes that the [inventory](../hw_tests/test-inventory.md) names.
vdev runs the aux's common code on simulated boards, with the real `link.aux`.

| ID | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| AX-01 | Reduce | medium | As S3-15 | `bus.spi` on vdev |
| AX-02 | Keep | high | **ELE.** Losses at speed on real wires: HD-17, HD-18, HD-29 | – |
| AX-03 | Reduce | medium | The order of first contact is protocol logic. The waveform was never captured | Fault proof |
| AX-04 ⚑ | Reduce | medium | Session change and record limit are logic on vdev. One real reset stays | Fault proof |
| AX-05 | Replace | medium | The refusal comes from common code that vdev runs; no defect recorded | Fault proof |
| AX-06 | Reduce | medium | Codecs and gains run on vdev. Exchange time and stacks are real ([#441](https://github.com/drivelinkorg/drivelink_v2/issues/441)) | Transfer time in the bus model |
| AX-07 | Keep | high | **PHY.** Motor and driver | – |
| AX-08 | Keep | medium | **PHY.** Servo on an aux output | – |
| AX-09 ⚑ | Reduce | medium | Loss of one command is an injected fault in shared code | Fault proof |
| AX-10 ⚑ | Reduce | medium | vdev unplugs a simulated aux and sees LinkLost | Real bus timing stays in AX-12 |
| AX-11 ⚑ | Reduce | medium | As AX-10, for one direction | A cut of one direction in `bus.sim` |
| AX-12 ⚑ | Keep | medium | **TIM.** The aux cuts its outputs without the main; the time at the pin is still unmeasured (`aux-fixture-timing`) | – |
| AX-13 | Keep | high | **SIL.** Held lines and recovery of real I2C units: HD-24 | – |
| AX-14 | Reduce | medium | Address and NACK handling run on `i2c_sim`; reading the straps stays | – |
| AX-15 | Keep | low | **ELE.** Two slaves on one bus; HD-19 was seen here and has no cause | Cause of HD-19 |
| AX-16 ⚑ | Keep | high | **SIL.** Bootloader handoff; found HD-20, HD-21, HD-22 | Reconsider if SIM1c runs the F411 image |
| AX-17 ⚑ | Reduce | medium | The decision is native-tested (`boot_decision`) | Fault proof |
| AX-18 ⚑ | Keep | medium | **FLA.** Real flash and reset in the middle of an update | – |
| AX-19 ⚑ | Keep | high | **SIL.** The ROM's answer and its wiring: HD-25 | – |
| AX-20 | Replace | medium | Agent and ROS see the same device as on vdev, and their tests run in CI | One aux layout in the agent and ROS tests |

### Other scripts, GUI, agent and ROS

BX-05 and BX-14 are tools, not tests (inventory, group E); they get no class.

| ID | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| BX-01 | Reduce | medium | As S3-15 | `bus.spi` on vdev |
| BX-02 | Reduce | medium | Register writes are native-tested on the shims; one read on silicon stays | – |
| BX-03 | Keep | high | **ELE.** Drive strength on real wires: HD-28, HD-29 | – |
| BX-04 ⚑ | Reduce | medium | Applying the drive in the bootloader is shared code | Fault proof |
| BX-05 | Tool | – | Register dump | – |
| BX-06 | Keep | medium | **SIL.** Real UART at eight rates and a gesture on K1; found HD-13 | – |
| BX-07 | Replace | high | A repeat: a second door to H7-04 (R-02), a hardware case | – |
| BX-08 | Keep | medium | **SIL.** USB reset and Windows reopening the port: HD-16 is of this kind | – |
| BX-09 ⚑ | Keep | high | **SIL.** Watchdog, NOR and crash record on silicon; found HD-08 | – |
| BX-10 ⚑ | Keep | high | **SIL.** IWDG of the F411: HD-15 | – |
| BX-11 ⚑ | Keep | medium | **SIL.** USB suspend and reset as cause of a disarm | – |
| BX-12 | Reduce | medium | The rate part is S3-20; the pin trial is `uart-pin-change` | As S3-20 |
| BX-13 | Reduce | high | The same code as the pytest cases, which carry the classes. Runs with a motor or sensor are open checks | – |
| BX-14 | Tool | – | Debugging | – |
| GU-01 | Reduce | medium | The dialogs run against vdev; the backend is `libdrivelink` | Fault proof |
| GU-02 | Reduce | medium | As GU-01. HD-03 was found here, and a vdev loop at 2 kHz would have shown it | A test of the group rate at 2 kHz |
| GU-03 | Keep | medium | **PHY.** Plant identification needs a real plant. Commands and Tune could be reduced | – |
| GU-04 | Reduce | medium | The panel can run on the simulated BNO055 | Calibration sequence in `i2c_sim` |
| GU-05 | Reduce | medium | The remote client runs in CI against a local agent; discovery across machines stays | Two hosts in containers |
| AG-01 | Reduce | medium | Packages are installed in CI; systemd with a device stays | – |
| RO-01 | Keep | high | **PHY.** Robot, motors and IMU | – |

### Open checks

| Check | Class | Conf. | Reason and evidence | Lacks |
|---|---|---|---|---|
| `arm-stop-gate` ⚑ | Reduce | low | The refusals were seen on vdev, and the wait has native tests. By reading, a board rarely meets the sweep ([PR 530](https://github.com/drivelinkorg/drivelink_v2/pull/530)); one run confirms it | – |
| `aux-closed-loop-disarmed` | Reduce | medium | As AX-06 | As AX-06 |
| `aux-fixture-timing` | Keep | high | **TIM.** Cutoff time at the aux pins | – |
| `aux-powered-closed-loop` | Keep | high | **PHY.** Motor | – |
| `aux-powered-servo` | Keep | high | **PHY.** Servo | – |
| `aux-scope-waveforms` | Keep | medium | **ELE.** Waveforms on the bus | – |
| `bno055-aux-shared-bus` | Keep | medium | **PHY.** Real sensor beside a slave on one bus | – |
| `bno055-calibration` | Keep | high | **PHY.** The sensor must be moved; behavior differed from its documentation (HD-04) | – |
| `bno055-measurement-scaling` | Keep | medium | **PHY.** Compared with marked turns. The factor itself is testable in software | – |
| `f411-aux-i2c-recovery` | Keep | high | **SIL.** Rerun after the fix of HD-24 | – |
| `f411-aux-timing` | Keep | high | **TIM.** As `aux-fixture-timing` | – |
| `f411-recovery-wired-boot0` ⚑ | Keep | high | **SIL.** ROM and BOOT0 | – |
| `gui-bno055-calibration` | Reduce | medium | As GU-04 | As GU-04 |
| `gui-motor-commands` | Reduce | medium | Release, Latch, Hold and Esc run on a mock plant | – |
| `gui-motor-plant-identification` | Keep | high | **PHY.** Real plant | – |
| `gui-motor-tune` | Reduce | medium | `gui-tune` runs the procedure on a mock plant; one real run stays | – |
| `h723-aux-fault-injection` | Keep | high | **ELE.** Faults on the wires | – |
| `h723-blank-nor-and-iwdg` ⚑ | Keep | high | **FLA.** First format of a blank part | – |
| `h723-install-power-cut` ⚑ | Keep | high | **FLA.** Loss of power, not a reset (vdev limits) | – |
| `h723-loader-hardware` ⚑ | Keep | high | **SIL.** Named as what only the bench shows | – |
| `h723-loader-pairing` ⚑ | Reduce | medium | The pairing decision is native-tested; the refusal in ROM DFU stays | – |
| `h723-loop-starvation` ⚑ | Keep | high | **SIL.** One IWDG reset and the task's name after it | – |
| `h723-other-nor` | Keep | high | **SIL.** Another flash part: HD-08 | – |
| `h723-runner-recovery` ⚑ | Reduce | medium | Runner logic with tests against fakes; one real pass stays | – |
| `h723-s3-aux-shared-runtime` | Reduce | medium | Regression after a move of code; AX-02 stays | – |
| `motor-pwm-filter-sweep` | Keep | high | **PHY.** Motor and scope | – |
| `motor-smoke-stall` ⚑ | Keep | high | **PHY.** Motor stopped by a stall | – |
| `motor-testgen-capture` | Keep | medium | **PHY.** Response of a motor | – |
| `mpu6050-breakout` | Keep | high | **PHY.** Real sensor; one module returned to sleep by itself | – |
| `pi-agent-discovery` | Reduce | medium | As GU-05 | As GU-05 |
| `pi-apt-upgrade` | Replace | medium | Needs no board: an arm64 virtual machine can install and upgrade | An arm64 machine with systemd in CI |
| `pi-package-deploy` | Reduce | medium | As AG-01; reboot with a device stays | – |
| `pi-uart-baud` | Keep | high | **SIL.** The Pi's UART and its clock | – |
| `pi-uart-clock` | Keep | high | **TIM.** Clock over that UART | – |
| `pi-uart-h723` | Keep | high | **SIL.** The same with the H723 | – |
| `q1-lint-script-paths` | Reduce | medium | Tests against fakes reach most script paths | Coverage of the bench scripts |
| `q2b-frames-diag-and-aux` | Reduce | medium | The frame limit is a build check; the link regression is in AX-02 | – |
| `q4-h723-aux-links` | Reduce | medium | Regression after a move of code; AX-02 stays | – |
| `q4-s3-generic-and-uart-app` | Reduce | medium | As S3-28, and a second image of the same code (R-04) | – |
| `ros-commands-on-stands` | Keep | high | **PHY.** Robot | – |
| `ros-robot-bringup` | Keep | high | **PHY.** Robot | – |
| `ros-state-on-stands` | Keep | high | **PHY.** Robot | – |
| `s3-interrupted-runs` ⚑ | Keep | high | **FLA.** App write interrupted | – |
| `s3-main-aux-i2c-400khz` | Keep | high | **ELE.** Pull-ups: without them 1,627 of about 10,000 exchanges were lost (2026-12-06) | – |
| `s3-main-aux-pair` | Keep | medium | **ELE.** As AX-02, for a pair last run on 2026-12-07 | – |
| `s3-r2-and-no-psram` | Keep | medium | **SIL.** Other PSRAM parts | Reconsider if SIM1c runs the real image |
| `s3-scheduled-nightly` | Reduce | low | Checks the schedule, not the firmware. hw_tests/D-5 has no schedule any more: `hw_tests` T6 decides | – |
| `servo-motion` | Keep | high | **PHY.** Servo | – |
| `servo-pulse-details` | Keep | high | **TIM.** Pulses that the fixture doesn't measure | – |
| `two-board-dispatch` | Reduce | low | As `s3-scheduled-nightly` | – |
| `uart-pin-change` | Keep | medium | **ELE.** Wires moved during the trial; the trial logic runs on vdev | – |

| | Keep | Reduce | Replace |
|---|---|---|---|
| Cases (98, and 2 tools) | 48 | 44 | 6 |
| Open checks (51) | 34 | 16 | 1 |

Two of the six cases under Replace, S3-18 and BX-07, repeat another hardware case. Software replaces the other four:
S3-02, S3-06, AX-05 and AX-20.

## 5. Areas

Every firmware file that selects a hardware case belongs to one area; the first match in the
[patterns](#areaspy) wins. *Selected today* is what `tools/hil.py affected` answers for a change of
one file, the largest answer in the area; `(part)` means that a case filter applies.

| Area | Paths | Selected today: S3 | H723 | Cases about the area | Keep among them |
|---|---|---|---|---|---|
| `BUS` Boot, update, safety | [Section 3](#3-boot-update-and-safety) | `bare-bench` | `nightly` or `recovery` | S3-04, S3-22, S3-23, S3-24, S3-25, S3-26, S3-F5, S3-F6, S3-F9, H7-F6, H7-F7, H7-R1, H7-R2, H7-R3, H7-R4, H7-R5, H7-R6, H7-R7, AX-04, AX-09, AX-10, AX-11, AX-12, AX-16, AX-17, AX-18, AX-19, BX-04, BX-09, BX-10, BX-11 | S3-22, S3-23, S3-25, S3-26, S3-F5, S3-F6, S3-F9, H7-F6, H7-F7, H7-R1, H7-R5, H7-R6, H7-R7, AX-12, AX-16, AX-18, AX-19, BX-09, BX-10, BX-11 |
| `STO` Storage | littlefs backend, key-value stores | `bare-bench` | `bare` | S3-01, S3-16, H7-04, BX-09 | BX-09 |
| `CORE` Other core services | Rest of `components/core` | `bare-bench` | `bare` | S3-01, S3-03, S3-05, S3-06, S3-07, S3-08, S3-16, H7-04 | – |
| `OS` OS layer | Rest of `core_os`; `os_base`, `rtos_util`, `diag`, both platforms | `nightly` | `bare` | S3-18, S3-19, S3-21, S3-27, H7-02, H7-03 | S3-19, S3-21, H7-02, H7-03 |
| `LINK` Host link | `link`, `uart_comm`, STM32 `usart` and `usb`, H723 `uart_link` | `nightly` | `bare` | S3-02, S3-05, S3-20, S3-21, S3-28, H7-01, H7-02, BX-06, BX-08 | S3-21, H7-01, H7-02, BX-06, BX-08 |
| `MOT` Motor and encoder | Rest of `mod_motor`; `cascade`, `pid`, `velocity_estimator`, ESP-IDF `motor_hal`, `rotary_encoder_hal` | `bare-bench` (part) | `nightly` | S3-09, S3-10, S3-11, H7-05, S3-F2, S3-F4, S3-F7 | S3-F2, S3-F4, S3-F7 |
| `SRV` Servo | Rest of `mod_servo`; ESP-IDF `servo_hal` | `bare` (part) | `nightly` | S3-12, S3-13, S3-F3, H7-F3 | S3-F3, H7-F3 |
| `TIM` STM32 timers and pins | STM32 `tim`, `gpio`, `module_adapters` | `bare` | `nightly` | H7-05, H7-06, H7-F2, H7-F3, H7-F4, H7-F5, H7-F8 | H7-F2, H7-F3, H7-F4, H7-F5, H7-F8 |
| `SENS` IMU | `mod_imu_i2c`, `imu_fusion`, `i2c_sim`, `vendor/xio_fusion` | `bare` | `bare` | S3-14 | – |
| `BUSD` Bus masters | `mod_bus`, `bus_master`, both platforms' I2C and SPI masters | `bare` | `bare` | S3-14, S3-15, BX-01, AX-02, AX-13 | AX-02, AX-13 |
| `AUX` Aux controllers | Rest of `mod_aux_link` and `aux_controller/`; STM32 slave drivers | `bare` | `bare` | S3-15, BX-01, AX-02, AX-06, AX-13, AX-14, AX-15 | AX-02, AX-13, AX-15 |
| `PIN` Pins and capabilities | `hwcaps`, `pin_drive` | `bare` | `bare` | S3-11, S3-17, H7-06, BX-02, BX-03 | BX-03 |
| `PROTO` Wire library | `protocol/` | `bare-bench` | `bare` | S3-02, S3-16, H7-04 | – |
| `CAT` Catalog and mocks | `module_catalog`, `mod_mock`, `module_seams`, `native.cmake` | `bare` | `bare` | S3-16, H7-04 | – |
| `TGT` Target settings | Rest of both targets; STM32 `cmake`, `config`, `cortex_m7` | `bare-bench` | `bare` | S3-19, H7-01, H7-03 | S3-19, H7-01, H7-03 |
| `FIX` Fixture | `fixture/` | `fixture` | `nightly-recovery` | S3-F1, H7-F1, H7-R1 | S3-F1, H7-F1, H7-R1 |

What the table shows:

- **Four areas hold no Keep case of their own:** `CORE`, `SENS`, `PROTO` and `CAT`. The only one of `STO` is a
  startup test that no suite runs. They stay on the bench because the suites selected for them also hold Keep
  cases that test something else: S3-19, S3-21, S3-22, H7-01, H7-02 and H7-03, and with `bare-bench`
  (`STO`, `CORE`, `PROTO`) also S3-23, S3-25 and S3-26.
- So software tests alone take no area off the bench. **The selection has to change as well**, from a
  whole suite to the cases about the area. That table belongs to T10 of `hw_tests` (hw_tests/D-35).
- An area leaves the bench only when *every* case selected for it is replaced or reduced out of
  the PR part ([design §5](design.md#5-evidence-bar)).
- A change of aux code selects the S3's `bare` cases, which run no aux firmware. The cases that would test it
  (AX) are never selected by path, so an aux PR's real bench cost is the wired session.
- STM32-only code selects the S3's `bare` suite through the last rule, `firmware/`, although nothing of
  it is in an S3 image ([#512](https://github.com/drivelinkorg/drivelink_v2/issues/512)).

## 6. Defects that hardware found

**Window:** 2026-11-14 to 2026-12-28. **Sources:** all 380 rows of the
[hardware log](../hardware-log.md) (2026-11-15 to 2026-12-28), the descriptions of all merged PRs in the
window, 97 issues, commits that name the bench, and 161 runner reports. Defects that left none of
these traces are missing.

**Could software have caught it?** *Yes*: a native test, a vdev test or a static check could. *Partly*: a
richer model than today's could. *Image*: perhaps, by running the real image in an emulator
(hypothesis, for SIM1c). *No*: hardware, SDK or wiring behavior nobody had modeled. *Open*: no cause known.

| ID | Date | Defect | Found by | Software? | With what |
|---|---|---|---|---|---|
| HD-01 | 2026-11-14 | Windows serial reads held replies between bytes ([PR 58](https://github.com/drivelinkorg/drivelink_v2/pull/58)) | Clock run | No | Behavior of the Windows driver |
| HD-02 | 2026-11-15 | Host stopped an OTA when a Boot message arrived before it was ready (log, H1b) | First OTA on a board | Yes | vdev restart with that order; covered since |
| HD-03 | 2026-11-18 | Link task sends each group once per ms: 4,996 samples lost at 2 kHz (log, H2d-1) | GU-02 | Yes | vdev loop at 2 kHz with a loss count |
| HD-04 | 2026-11-26 | BNO055 start refused: stale `SYS_ERR`, then reserved bits in `OPR_MODE` ([PR 133](https://github.com/drivelinkorg/drivelink_v2/pull/133)) | Real sensor | No | A model from the datasheet has neither. `i2c_sim` can hold them now |
| HD-05 | 2026-12-03 | ESP-IDF I2C slave driver keeps stale data after a partial read; a timeout of one tick fails (log, aux phase 2) | Trial firmware | No | SDK behavior |
| HD-06 | 2026-12-05 | Stats task of the S3 aux had 940 B of stack left ([PR 167](https://github.com/drivelinkorg/drivelink_v2/pull/167)) | Aux bring-up | Image | Stack mark of the running image |
| HD-07 | 2026-12-12 | Built-in USB-JTAG lost power without its driver (`24f42cb4`) | S3 bare board | No | SDK and silicon |
| HD-08 | 2026-12-12 | NOR part of the board not in the ID list (log, M7b) | BX-09 | No | A part nobody had listed |
| HD-09 | 2026-12-15 | A large H723 update takes 35.1 s, the host waits 30 s ([#415](https://github.com/drivelinkorg/drivelink_v2/issues/415)) | H7-R7 | No | Real flash times |
| HD-10 | 2026-12-15 | NOR wait reports a timeout for a finished write when the poll comes late ([PR 290](https://github.com/drivelinkorg/drivelink_v2/pull/290), likely cause) | H7-R4 | Yes | Native test with a late poll, if the cause is right (hypothesis: seen once, found by reading) |
| HD-11 | 2026-12-16 | STM32 encoder counts 2 before its pins settle (`d45a2578`) | H7-05 | Partly | Timer model that reacts to pin levels; the register shim passed |
| HD-12 | 2026-12-16 | H723 SAVE fails until the next reboot, twice ([#319](https://github.com/drivelinkorg/drivelink_v2/issues/319)) | H7-06, H7-04 | Open | – |
| HD-13 | 2026-12-17 | An empty layout of about 2 KB on the `main` stack (`76894409`) | BX-06 | Yes | The frame limit of 1,024 B (static_analysis/D-47) refuses its frame of 2,240 B; it came later |
| HD-14 | 2026-12-20 | USB string longer than its buffer, F411 faults (`8155b122`) | F411 bring-up | Yes | Compile-time check or address sanitizer |
| HD-15 | 2026-12-20 | IWDG setting lost after ROM DFU, first reset after 24 s (`bced5f87`) | F411 bring-up | No | State that the ROM leaves behind |
| HD-16 | 2026-12-20 | F411's identity line is lost when Windows opens the port late (`8155b122`) | F411 bring-up | Partly | Host test with a late open |
| HD-17 | 2026-12-20 | Edge glitch on NSS resets the SPI slave inside a frame (`85854278`) | AX-02 | No | Signal quality |
| HD-18 | 2026-12-20 | Ringing at high pin drive corrupts frames at 10 MHz (`85854278`) | AX-02 | No | Signal quality |
| HD-19 | 2026-12-21 | F411 on I2C gone for about 102 s ([#417](https://github.com/drivelinkorg/drivelink_v2/issues/417)) | AX-15 | Open | Perhaps the wiring |
| HD-20 | 2026-12-22 | F411 bootloader needs 17 KB of stack and has 12 KB (`7f8a23af`) | AX-16 | Yes | Stack usage limit, added by the fix |
| HD-21 | 2026-12-22 | `SystemInit()` overwrites the vector table address (`7f8a23af`) | AX-16 | Image | F411 image up to the first interrupt |
| HD-22 | 2026-12-22 | Console task of the F411 down to 924 B of stack (`7f8a23af`) | AX-16 | Image | As HD-06 |
| HD-23 | 2026-12-24 | The FPU pins the UART task to the core of the stalled loop: status and commands wait ([#397](https://github.com/drivelinkorg/drivelink_v2/issues/397)) | S3-26 | Image | Emulator with two cores and ESP-IDF's scheduler |
| HD-24 | 2026-12-24 | H723 I2C stays BUSY after an aux reset, loop overrun of 31 ms (`1f028eda`) | AX-19 | No | A native test exists since; the state itself came from the wires |
| HD-25 | 2026-12-23 | F411's ROM doesn't answer with a USB data cable attached ([PR 355](https://github.com/drivelinkorg/drivelink_v2/pull/355)) | AX-19 | No | ROM behavior |
| HD-26 | 2026-12-21 | H723 save request times out, 3 of about 1,500 ([#435](https://github.com/drivelinkorg/drivelink_v2/issues/435)) | Stress run | Open | – |
| HD-27 | 2026-12-24 | `motor_mock` fails in its setup on 3 of 67 fresh boots ([#420](https://github.com/drivelinkorg/drivelink_v2/issues/420)) | S3-09 | No | Explained since (D-100): a lost frame, fixed in [PR 516](https://github.com/drivelinkorg/drivelink_v2/pull/516), and pauses of the PC beyond the command watchdog of 1 s |
| HD-28 | 2026-12-26 | S3 aux has the fault of HD-07 (`41f57474`) | BX-03 | Yes | The settings check that `bench_fw.py` has for the main, applied to the aux |
| HD-29 | 2026-12-26 | S3 aux loses all frames at 10 MHz with medium drive on the jumper harness ([PR 477](https://github.com/drivelinkorg/drivelink_v2/pull/477)) | BX-03 | No | Signal quality, inferred from an A/B run as in HD-18, not measured |

- **Where they come from:** 14 from wired aux runs and aux bring-up, 4 from cases of the H723 runner, 2
  from the S3 runner's bare-board suites (HD-23, HD-27), 9 from other scripts and first runs. Dates are those
  of the fix or the first record.
- **Difference to `hw_tests`:** its [parity audit](../hw_tests/aux-controller-parity.md#defects-these-runs-found)
  says that no software could have found the F411's stack, vector table and USB string defects. This
  audit splits them: HD-14 and HD-20 are visible to static checks, HD-21 and HD-22 perhaps to an emulator.
- **Tests and tools:** hardware runs also found faults in the harness itself: conformance on
  the H723 without its exclusions, a clock case that was too short, the servo smoke's park loop (#493), the
  DFU writer's order of sectors (`44d850b`), and first runs of both fixture suites. They cost bench
  time, but no product defect hid behind them. So did stack marks compared with an outdated reference: `core_cfg`
  on 2026-12-15 had 4,456 B free, and the reference was changed, not the firmware (`81356f85`).
- **Safety and command defects that hardware did not find:** [#373](https://github.com/drivelinkorg/drivelink_v2/issues/373) (DISARM leaves a queued ARM) and
  [#432](https://github.com/drivelinkorg/drivelink_v2/issues/432) (K1 resets into DFU while armed) came from reading the code;
  [#322](https://github.com/drivelinkorg/drivelink_v2/issues/322) and [#434](https://github.com/drivelinkorg/drivelink_v2/issues/434) (valid commands refused) from software tests in CI.

### Bench runs that found nothing

The 31 PRs of section 7 whose bench ran, by the areas their code touches (a PR counts in each of
its areas). *Nothing* means that the runs met no confirmed and no
unexplained product defect, new or known. Such a run still showed that the change works on a board.

| Area | PRs that change it | Bench ran | Found nothing |
|---|---|---|---|
| `BUS` Boot, update, safety | 33 | 21 | 11 |
| `STO` Storage | 6 | 3 | 1 |
| `CORE` Other core services | 14 | 7 | 4 |
| `OS` OS layer | 15 | 7 | 3 |
| `LINK` Host link | 5 | 4 | 2 |
| `MOT` Motor and encoder | 4 | 3 | 1 |
| `SRV` Servo | 2 | 1 | 1 |
| `TIM` STM32 timers and pins | 11 | 7 | 3 |
| `SENS` IMU | 9 | 6 | 5 |
| `BUSD` Bus masters | 14 | 10 | 7 |
| `AUX` Aux controllers | 18 | 14 | 7 |
| `PIN` Pins and capabilities | 12 | 7 | 5 |
| `PROTO` Wire library | 29 | 17 | 10 |
| `CAT` Catalog and mocks | 10 | 7 | 7 |
| `TGT` Target settings | 24 | 17 | 10 |

- Found: PRs 290, 294, 303, 312, 331, 338, 355, 390 and 477. Unexplained: 317 (HD-12 again), 334 (HD-19),
  339 (HD-26) and 405 (HD-27).
- Eight of the nine brought up new hardware support, a new boot path or new pin settings. PR 390 found
  HD-23, which its own change had not caused.
- None of the PRs that only moved, renamed or reduced code (316, 317, 326, 332, 474, 482, 495, 522)
  found a product defect that the change had caused.

## 7. Baselines

All counts end at 2026-12-28T13:11:46Z, when PR 538 merged. `counts.py` in the appendix repeats them.

### PRs without a bench run (main measure)

**Rule** (D-16, D-17). Merged from 2026-12-14; at least one file of main or aux firmware whose code
changed, compared without comments and spaces against the first parent of the merge; no sync or promote
PR. Files that no device runs don't count: tests, native backends, simulations, the fixture's part of
`vendor/`, presets. The class is read from the PR description by hand.

| Record | PRs | Share | Touch the list of section 3 | PRs |
|---|---|---|---|---|
| **Stated as not needed** | **10** | **19 %** | 3 | 300, 340, 341, 374, 395, 455, 475, 500, 504, 527 |
| Bench ran | 31 | 58 % | 21 | 290, 294, 302, 303, 312, 313, 316, 317, 324, 326, 329, 330, 331, 332, 334, 335, 338, 339, 353, 355, 378, 389, 390, 404, 405, 449, 474, 477, 482, 495, 522 |
| Deferred or skipped | 12 | 23 % | 9 | 270, 271, 278, 280, 295, 299, 304, 380, 381, 382, 391, 530 |
| Nothing recorded | 0 | 0 % | 0 | – |
| All | 53 | | 33 | |

- **Difference to the plan.** The plan named 60 PRs. Seven of them change no code that a device runs
  (252, 277, 296, 342, 383, 448) or promote a branch (385). With them the share is 12 of 60, 20 %.
- **Borderline:** 304 ran one aux case, which failed, and deferred the rest. 378 skipped the S3. PRs
  374, 504 and 527 change little more than text.
- **Evidence behind the ten:** binaries or object code compared (341, 475, 500), only comments, descriptions or registry text
  (340, 374, 455, 527), test and native code with little firmware (300, 395), one line (504).

What `hil.py affected` would select for them today:

| S3 | H723 | PRs |
|---|---|---|
| `bare-bench` | `bare` | 18 |
| `nightly` | `bare` | 8 |
| `bare-bench` | `nightly` | 6 |
| `bare-bench` | `recovery` | 5 |
| `bare-bench` | `nightly-recovery` | 5 |
| `nightly` | `nightly-recovery` | 3 |
| `bare` | `bare` | 3 |
| `nightly` | `nightly` | 2 |
| `bare` | `recovery` | 1 |
| `bare-bench` or `bare` | – | 2 |

### Wait for the bench

**Rule.** From the end of the PR's first green CI run to its first commit that adds a row to the
hardware log. Counted are the 31 PRs whose bench ran; those with the row first are left out.

28 PRs: **median 9.8 h, 90th percentile 32.6 h, maximum 43.7 h.** The commit follows the run, so the
run's own length is inside. In the other three (339, 378, 405) the row came before green CI.

### Bench time

**Rule.** Runner reports in `C:/hil/state`, end minus start; a week is an ISO week. "No pass" is any
verdict but `pass` and `pass-after-rerun`.

| Week | S3 runs | S3 h | without a pass, h | H723 runs | H723 h | without a pass, h |
|---|---|---|---|---|---|---|
| 50 (from 12-08) | 32 | 6.9 | 0.6 | – | – | – |
| 51 | 31 | 5.9 | 2.1 | 42 | 4.3 | 1.7 |
| 52 | 25 | 4.4 | 1.1 | 20 | 2.9 | 0.0 |
| 53 (one day) | 6 | 1.5 | 0.2 | 5 | 1.5 | 0.0 |

| Suite | S3 runs | S3 h | H723 runs | H723 h |
|---|---|---|---|---|
| `bare` | 23 | 3.3 | 46 | 4.5 |
| `bare-bench` | 32 | 7.7 | – | – |
| `fixture` | 7 | 0.4 | 5 | 0.4 |
| `nightly` | 32 | 7.3 | – | – |
| `recovery`, `nightly-recovery` | – | – | 16 | 3.8 |

161 runs, 27.4 h, of which 50 runs and 5.8 h (21 %) gave no pass. One report has no end time and counts
as 0 h. The method is that of the [performance audit](../hw_tests/performance-audit.md), with one more day.

**Wired aux** (*estimate*): 120 cases in 10 folders between 2026-12-16 and 2026-12-26, **about 10.7 h**. The
reports hold no times, so file times stand for them; a gap of over an hour splits a session. Setup before
the first file is missing.

### Time at the bench

**Not measurable today.** Nothing records when the user is at the bench. Two lower bounds from the window
of the main measure (*estimates*): the 10.7 h of wired aux work above, and 21 of 208 log rows, on 9 of 14 days,
that name a hand step (a button, a cable, a strap, a power cycle). To measure it, the scripts would have to
record each prompt and the time until its answer.

### Open deferred checks (guard)

**Rule.** Files in `plans/hardware-checks/`, by `needs:`. This initiative has added none.

| Needs | Checks |
|---|---|
| Nothing but the boards and a person | 18 |
| Motor | 6 |
| Motor and scope | 1 |
| Pi | 6 |
| Pi and robot, with a motor or a BNO055 | 3 |
| Fixture | 4 |
| BNO055 | 4 |
| MPU6050 | 1 |
| Servo | 2 |
| Scope | 2 |
| Another board | 2 |
| Pull-ups | 1 |
| UART adapter | 1 |
| **All** | **51** |

27 of them name a phase that will run them.

### Escaped defects (guard)

**Rule.** Defects in an area that no longer needs a bench run for each PR, found by anyone after the merge.
**Baseline: 0 by definition**, since no area has left the bench. To compare later: of the 97 issues, those that name
one of the ten PRs merged without a bench run report no firmware defect that the PR caused (*verified* by
search; it says little, because these PRs hardly changed behavior).

No single run covers everything. The last passes in the retained reports:

| Part | Board | Last pass |
|---|---|---|
| Normal and bench image | S3 | 2026-12-28, `0e146bf` |
| `generic` image | S3 | 2026-12-28, `c32f9cc` |
| UART app | S3 | 2026-12-25, `c2f92f0` |
| OTA campaign | S3 | 2026-12-26, `1773acd` |
| Fixture | S3 | 2026-12-28, `412344d` |
| Normal image and recovery | H723 | 2026-12-28, `0e146bf` |
| Fixture | H723 | 2026-12-27, `412344d` |
| Whole `nightly-recovery` | H723 | 2026-12-26, `0b4179a` |
| Whole `nightly` with the fixture | S3 | 2026-12-14, `cefb04a`, without the OTA case and before the `generic` image was part of it |

The scheduled S3 nightlies of 2026-12-27 and 2026-12-28 ran no case: the first deferred all 90, the second stopped
on a stale build setting.

### CI time (guard)

**Rule.** Successful first attempts of pull request runs, on the branches of the 53 PRs, from start to last
update. 177 runs: **median 10.4 min, 90th percentile 17.7 min**, maximum 26.1. The median includes draft runs, which leave
jobs out.

## 8. Limits, and what SIM1d has to settle

**Limits**

- One PC's evidence. Runs elsewhere or with another state folder are missing.
- Most hardware runs tested code that had passed CI, so "never failed" is weak evidence.
- The record of a PR is what its author, mostly an agent, wrote. Section 7 trusts it.
- Classes and answers on software come from reading. No fault was injected and no image was emulated.
- The filter compares whole files without comments, so moved code counts as changed.

**For SIM1d**

1. Confirm the list of section 3, and decide whether equal object code may stand for the bench run and
   whether `diag` belongs on it.
2. The areas `CORE`, `SENS`, `PROTO` and `CAT` are the first candidates to leave the PR bench. Alone they bring
   little: 6 PRs touch only them (316, 324, 374, 389, 455, 527), and 3 of these had no bench run anyway. With `OS`, `PIN` and
   `BUSD`, which hold Keep cases of their own, it would be 13.
3. Both changes are needed for that: tests that meet the evidence bar, and a selection by case
   instead of by suite (T10 of `hw_tests`).
4. Classes that depend on SIM1c: S3-19, S3-23, H7-03, AX-16 and `s3-r2-and-no-psram`. With the real images in an
   emulator, up to four of the past defects would have been in reach.
5. What vdev lacks most often in section 4: motor and encoder types over simulated MCPWM, PCNT and TIM,
   `bus.spi`, and a serial port on Windows for the raw smokes. SIM1b judges the effort.
6. HD-10, HD-12, HD-19 and HD-26 have no proven cause. A software test can't claim to cover them. HD-27 had none until D-100.

## Appendix: scripts

Not merged as tools (design §6). Save them in one folder and run them from the repository root.

### areas.py

The areas of section 5 and the list of section 3 (`BUS`).

```python
# First match wins; a pattern ending in / is a prefix; {a,b} expands.
import re,itertools
C='firmware/components/'; I='firmware/platforms/esp_idf/'; T='firmware/platforms/stm32/'; H='firmware/targets/stm32h723/'; E3='firmware/targets/esp32s3/'; A='aux_controller/'
AREAS={
'BUS':[C+'core/src/{safety,boot,loop,core,command_system,command_service,ota_service,aux_update_service,link_service}.cpp',
 C+'core/include/core/{arm_state,boot,safe_mode,loop,core,command_service,ota_service,aux_update_service,aux_update,link_service,connection_guard,core_link}.hpp',
 C+'core/backend/freertos/src/core_link.cpp', C+'fw_update/',
 C+'core_os/include/core_os/{boot_info,ota,periodic_task}.hpp', C+'core_os/include/core_os/detail/periodic_checks.hpp', C+'core_os/backend/freertos/src/periodic_task_freertos.cpp',
 I+'core_os/src/{core_os_idf,ota_idf,periodic_task_idf,system_diagnostics_idf}.cpp', I+'core_os/src/app_descriptor_idf.hpp', I+'core_os/include/core_os/crash_capture.hpp',
 E3+'main/{main,app_descriptor}.cpp', E3+'partitions.csv', E3+'sdkconfig*',
 T+'{boot,flash,nor,octospi,iwdg,cortex_m}/', T+'cortex_m7/src/{fault_handlers,rom_jump,sram_retention}.cpp', T+'cortex_m7/include/stm32_cm7/{fault_handlers,rom_jump,sram_retention}.hpp',
 T+'core_os/src/{watchdog,ota_stm32,core_os_stm32,crash_report_check,periodic_task_stm32,timer_service}.cpp', T+'core_os/include/stm32_core_os/{watchdog,watchdog_supervisor,crash_report,timer_queue}.hpp',
 H+'{bootloader,app,linker}/', H+'memory_map.json', H+'config/memory_map.hpp.in', H+'src/{startup_init,platform_hooks,app_descriptor,m7b_bench}.{cpp,hpp}',
 C+'mod_motor/src/pwm_dir.cpp', C+'mod_motor/include/mod_motor/shared_logic.hpp', C+'mod_servo/src/servo_pwm.cpp', C+'mod_servo/include/mod_servo/{shared_logic,hardware}.hpp',
 C+'mod_aux_link/src/{engine,module,aux_controller,update_driver,rom_driver}.cpp', C+'mod_aux_link/include/mod_aux_link/{engine,module,update_driver,rom_driver}.hpp',
 A+'common/src/{watchdog,channel_bank,link_slave,program_handler}.cpp', A+'common/include/drivelink/aux_common/{watchdog,channel_bank,link_slave,program_handler}.hpp',
 A+'bootloader/', A+'runtime/src/link_runner.cpp', A+'runtime/include/drivelink/aux_runtime/{link_runner,watchdog_handover,adapters}.hpp', A+'runtime/{idf,stm32}/',
 A+'targets/stm32f411/src/{boot_main,boot_no_channels,shared_region,faults,app_descriptor,main}.cpp', A+'targets/stm32f411/src/{boot_startup,startup}.s', A+'targets/stm32f411/src/shared_region.hpp', A+'targets/stm32f411/linker/', A+'targets/stm32f411/memory_map.json', A+'targets/esp32s3/main/app_main.cpp'],
'STO':[C+'core_os/backend/littlefs/', C+'core_os/include/core_os/kv_store.hpp', I+'core_os/src/kv_store_idf.cpp', T+'core_os/src/kv_store_stm32.cpp', H+'config/nor_bus.hpp'],
'CORE':[C+'core/'],
'OS':[C+'{core_os,os_base,rtos_util,diag}/', I+'{core_os,core,os_base,rtos_util,diag}/', T+'core_os/'],
'LINK':[C+'link/', I+'uart_comm/', T+'{usart,usb}/', 'firmware/test/uart_comm/', H+'src/uart_link.{cpp,hpp}'],
'MOT':[C+'{mod_motor,cascade,pid,velocity_estimator}/', I+'{motor_hal,rotary_encoder_hal}/', I+'module_adapters_idf/src/motor_hw_idf.cpp'],
'SRV':[C+'mod_servo/', I+'servo_hal/', I+'module_adapters_idf/src/servo_hw_idf.cpp'],
'TIM':[T+'{tim,gpio,module_adapters}/'],
'SENS':[C+'{mod_imu_i2c,mod_imu_bno055,imu_fusion,i2c_sim}/', 'vendor/xio_fusion/'],
'BUSD':[C+'{mod_bus,bus_master}/', I+'bus_master_idf/', T+'{bus_master,i2c_v2,spi_h7}/', H+'src/bus_irqs.cpp'],
'AUX':[C+'mod_aux_link/', I+'module_adapters_idf/src/reset_line_idf.cpp', T+'{i2c_v1_slave,spi_v1_slave,slave_buffers}/', A],
'PIN':['hwcaps/', C+'pin_drive/', I+'module_adapters_idf/src/pin_drive_idf.cpp'],
'PROTO':['protocol/'],
'CAT':[C+'{module_catalog,mod_mock}/', C+'native.cmake', I+'{module_seams,module_adapters_idf}/'],
'TGT':[E3,H,T+'{cmake,config,cortex_m7}/','firmware/COLCON_IGNORE'],
'FIX':['fixture/']}
def expand(p):
    m=re.search(r'\{([^{}]*)\}',p)
    return [p] if not m else [q for x in m[1].split(',') for q in expand(p[:m.start()]+x+p[m.end():])]
FLAT=[(a,q) for a,ps in AREAS.items() for p in ps for q in expand(p)]
def hit(f,q): return f.startswith(q) if q.endswith('/') else f.startswith(q[:-1]) if q.endswith('*') else f==q
def area(f): return next((a for a,q in FLAT if hit(f,q)),None)
```

### counts.py

Main measure, selection, CI, wait, bench time and wired aux. The classes of PRs and what their runs found are read by hand.

```python
"""python counts.py DATA, from the repository root. DATA holds pages of the GitHub REST API as saved:
pr/N.json (pulls?state=closed) and ci/N.json (actions/runs?event=pull_request)."""
import collections, concurrent.futures as cf, datetime as D, glob, json, os, re, statistics as st, subprocess, sys
S = sys.argv[1]; sys.path[:0] = ['tools', os.path.dirname(os.path.abspath(__file__))]
from areas import AREAS, area
from hil import select_affected
LO, HI = '2026-12-14T00:00:00Z', '2026-12-28T13:11:46Z'            # HI: PR 538 merged
RAN = {290,294,302,303,312,313,316,317,324,326,329,330,331,332,334,335,338,339,353,355,378,389,390,404,405,449,474,477,482,495,522}
DEFERRED = {270,271,278,280,295,299,304,380,381,382,391,530}; NOT_NEEDED = {300,340,341,374,395,455,475,500,504,527}; NOTHING = set()
FOUND, SUSPECTED = {290,294,303,312,331,338,355,390,477}, {317,334,339,405}
FW = re.compile(r'^(firmware/(components|platforms|targets)/|aux_controller/(common|runtime|bootloader|targets)/|protocol/|hwcaps/|vendor/)')
SKIP = re.compile(r'\.md$|/test/|/notices/|^firmware/components/i2c_sim/|/backend/native/|/src/(sim|native)/|native\.cmake$'
                  r'|CMakePresets\.json$|^vendor/(MANIFEST|tinyusb/src/(host|osal|portable/raspberrypi))|protocol/defs/planning\.yaml$')
git = lambda *a: subprocess.run(['git', *a], capture_output=True).stdout.decode('utf-8', 'replace')
pages = lambda d: [x for f in sorted(glob.glob(f'{S}/{d}/*.json')) for x in json.load(open(f, encoding='utf-8'))]
when = lambda s: D.datetime.fromisoformat(s.replace('Z', '+00:00'))
p90 = lambda v: sorted(v)[int(.9 * len(v))]
par = lambda f, xs: list(cf.ThreadPoolExecutor(8).map(f, xs))

def code(f, t):
    """The text of a file without comments and spaces."""
    hashes = re.search(r'\.(ya?ml|py|txt|cmake|defaults)$|/(Kconfig|sdkconfig)[^/]*$', f)
    return re.sub(r'\s+', '', re.sub(r'(?m)#.*$', '', t) if hashes else re.sub(r'(?s)/\*.*?\*/|//[^\n]*', '', t))

def texts(names):
    """The content of each `commit:path`, from one git process; empty where there is no such file."""
    out = subprocess.run(['git', 'cat-file', '--batch'], input='\n'.join(names).encode(), capture_output=True).stdout; i = 0
    for n in names:
        j = out.index(b'\n', i); head = out[i:j].split(); size = int(head[2]) if len(head) == 3 and head[1] == b'blob' else -1
        yield n, out[j + 1:j + 1 + size].decode('utf-8', 'replace') if size >= 0 else ''
        i = j + 1 + (size + 1 if size >= 0 else 0)

def changed(p):
    m = p['merge_commit_sha']
    return git('diff', '--name-only', '--no-renames', m + '^1', m).split()

prs = [p for p in pages('pr') if p['merged_at'] and LO <= p['merged_at'] <= HI
       and not re.search(r'(?i)sync main|promote', p['title']) and p['head']['ref'] != 'pin_drive']
files = dict(zip((p['number'] for p in prs), par(changed, prs)))
pairs = [(p, f, p['merge_commit_sha']) for p in prs for f in files[p['number']] if FW.match(f) and not SKIP.search(f)]
text = dict(texts([f'{m}{r}:{f}' for _, f, m in pairs for r in ('^1', '')]))
device = collections.defaultdict(list)                            # files that changed in more than comments and spaces
for p, f, m in pairs:
    if code(f, text[f'{m}^1:{f}']) != code(f, text[f'{m}:{f}']): device[p['number']].append(f)
got = {p['number']: (p, files[p['number']], device[p['number']]) for p in prs if device[p['number']]}
groups = {'bench ran': RAN, 'deferred or skipped': DEFERRED, 'not needed': NOT_NEEDED, 'nothing recorded': NOTHING}
assert set(got) == set().union(*groups.values()), set(got) ^ set().union(*groups.values())
sel = {n: (select_affected('x', files=f), select_affected('x', files=f, kind='h723')) for n, (_, f, _) in got.items()}
at = {n: {area(f) for f in d} - {None} for n, (_, _, d) in got.items()}
print('MAIN MEASURE', len(got), {k: len(v) for k, v in groups.items()}, 'touch BUS', {k: sum('BUS' in at[n] for n in v) for k, v in groups.items()})
print('SELECTED', collections.Counter((a['suite'], b['suite']) for a, b in sel.values()), 'narrowed by case', sum(bool(a['only']) for a, _ in sel.values()))
for k in AREAS:
    r = [n for n in RAN if k in at[n]]
    print('AREA', k, 'PRs', sum(k in v for v in at.values()), 'ran', len(r), 'found nothing', sum(n not in FOUND | SUSPECTED for n in r))

ci = pages('ci'); green = [x for x in ci if x['conclusion'] == 'success' and x['created_at'] < HI]
mins = [(when(x['updated_at']) - when(x['run_started_at'])).total_seconds() / 60 for x in green
        if x['run_attempt'] == 1 and x['head_branch'] in {p['head']['ref'] for p, _, _ in got.values()}]
print('CI min', len(mins), 'median', round(st.median(mins), 1), 'p90', round(p90(mins), 1), 'max', round(max(mins), 1))

def wait(n):
    """Hours from the PR's first green CI run to its first commit that adds a hardware log row."""
    p = got[n][0]; m = p['merge_commit_sha']; log = 'plans/hardware-log.md'
    row = next((int(l.split()[1]) for l in git('log', '--no-merges', '--reverse', '--format=%H %ct', f'{m}^1..{m}^2', '--', log).splitlines()
                if '+| 20' in git('show', '--format=', '-U0', l.split()[0], '--', log)), None)
    g = min((when(x['updated_at']).timestamp() for x in green if x['head_branch'] == p['head']['ref']), default=None)
    return (row - g) / 3600 if row and g and g <= row else None
w = [x for x in par(wait, sorted(RAN)) if x is not None]
print('WAIT h', len(w), 'median', round(st.median(w), 1), 'p90', round(p90(w), 1), 'max', round(max(w), 1))

week, suite, verdicts = [collections.defaultdict(lambda: [0, 0., 0, 0.]) for _ in range(2)] + [collections.Counter()]
for f in glob.glob('C:/hil/state/20*/report.json'):
    d = json.load(open(f, encoding='utf-8')); r = d.get('run')
    if not r or r['started'] >= HI[:19]: continue
    h = (when(r['ended']) - when(r['started'])).total_seconds() / 3600 if r.get('ended') else 0
    kind = r.get('board_kind') or 'esp32s3'; verdicts[d['verdict']] += 1
    for t, k in (week, when(r['started']).strftime('%G-W%V')), (suite, r['suite']):
        x = t[kind, k]; x[0] += 1; x[1] += h
        if not d['verdict'].startswith('pass'): x[2] += 1; x[3] += h
for t in week, suite:
    for k in sorted(t): print('RUNS', *k, *(round(v, 1) for v in t[k]))
print('RUNS all', [round(sum(x[i] for x in week.values()), 1) for i in range(4)], dict(verdicts))

aux = collections.defaultdict(list)                               # wired aux: sessions split by a gap of an hour
for root, dirs, files in os.walk('C:/hil/state'):
    rel = os.path.relpath(root, 'C:/hil/state').replace(os.sep, '/')
    if rel.startswith('source') or re.fullmatch(r'20[^/]*', rel): dirs[:] = []; continue
    if 'report.json' in files and json.load(open(root + '/report.json', encoding='utf-8')).get('case'):
        t = [os.path.getmtime(p) for p in glob.glob(root + '/**', recursive=True) if os.path.isfile(p)]
        aux[rel.split('/')[0]].append((min(t), max(t)))
total = 0
for v in aux.values():
    v.sort(); a, b = v[0]
    for s, e in v[1:]:
        if s - b > 3600: total += b - a; a = b = s
        b = max(b, e)
    total += b - a
print('WIRED AUX folders', len(aux), 'cases', sum(map(len, aux.values())), 'hours', round(total / 3600, 1))
```

### complete.py

The gate of the phase.

```python
"""python complete.py, from the repository root: the gate of SIM1a against the audit document."""
import collections, os, re, subprocess, sys
sys.path[:0] = ['tools', os.path.dirname(os.path.abspath(__file__))]
from areas import AREAS, FLAT, area, hit
from hil import select_affected
doc = open('plans/simulation/audit-hardware-tests.md', encoding='utf-8').read(); bad = []
rows = [[c.strip() for c in l.strip('|').split('|')] for l in doc.split('\n') if l.startswith('| ')]
cls = {r[0].strip('` ⚑').strip('` '): r for r in rows if len(r) == 5 and r[1] in ('Keep', 'Reduce', 'Replace', 'Tool')}
sn = lambda p, n: {f'{p}{i:02d}' for i in range(1, n + 1)}
cases = (sn('S3-', 28) | {f'S3-F{i}' for i in range(1, 10)} | sn('H7-', 6) | {f'H7-F{i}' for i in range(1, 10)}
         | {f'H7-R{i}' for i in range(1, 8)} | sn('AX-', 20) | sn('BX-', 14) | sn('GU-', 5) | {'AG-01', 'RO-01'})
inv = open('plans/hw_tests/test-inventory.md', encoding='utf-8').read()
known = set(re.findall(r'^\| ((?:S3|H7|AX|BX|GU|AG|RO)-\w+) \|', inv, re.M))
if known - cases: bad.append(('in the inventory only', known - cases))
checks = {f[:-3] for f in os.listdir('plans/hardware-checks') if f.endswith('.md') and f != 'README.md'}
if set(cls) != cases | checks: bad.append(('without a class, or unknown', set(cls) ^ (cases | checks)))
for k, r in cls.items():
    if r[1] == 'Keep' and not re.match(r'\*\*(SIL|TIM|ELE|FLA|SDK|PHY|PER)\.\*\* \S', r[3]): bad.append(('Keep without a reason', k))
    if r[1] == 'Replace' and '⚑' in r[0]: bad.append(('safety case classed Replace', k))
    if r[1] != 'Tool' and r[2] not in ('high', 'medium', 'low'): bad.append(('no confidence', k))
files = subprocess.run(['git', 'ls-tree', '-r', '--name-only', 'b1fb0781'], capture_output=True, text=True).stdout.split()
fw = [f for f in files if f.startswith(('firmware/', 'aux_controller/', 'protocol/', 'hwcaps/', 'vendor/', 'fixture/'))]
picks = [f for f in fw if any(select_affected('x', files=[f], kind=k)['suite'] for k in ('esp32s3', 'h723'))]
if [f for f in picks if not area(f)]: bad.append(('path without an area', [f for f in picks if not area(f)]))
gone = 'firmware/components/mod_imu_bno055/'                      # only older PRs have it
dead = [q for _, q in FLAT if q != gone and not any(hit(f, q) for f in files)]
if dead: bad.append(('pattern without a file', dead))
seen = set()
for r in rows:
    m = re.match(r'`([A-Z]+)` ', r[0])
    if len(r) == 6 and m:
        seen.add(m[1]); about, keep = re.findall(r'[A-Z]\w-\w+', r[4]), re.findall(r'[A-Z]\w-\w+', r[5])
        if m[1] == 'BUS' and set(about) != {k for k in cases if k in cls and '⚑' in cls[k][0]}: bad.append('BUS row and ⚑ differ')
        if keep != [c for c in about if cls.get(c, r)[1] == 'Keep']: bad.append(('Keep column', m[1], [c for c in about if cls.get(c, r)[1] == 'Keep']))
if seen != set(AREAS): bad.append(('areas', seen ^ set(AREAS)))
hd = [r for r in rows if r[0].startswith('HD-')]
if any(len(r) != 6 or r[4] not in ('Yes', 'Partly', 'Image', 'No', 'Open') for r in hd): bad.append('defect without an answer')
if {x for x in re.findall(r'HD-\d+', doc)} - {r[0] for r in hd}: bad.append('unknown defect')
flag = lambda k: cls[k][1] if k in cls else 'none'
print('cases', collections.Counter(map(flag, cases)), 'checks', collections.Counter(map(flag, checks)))
print('defects', len(hd), collections.Counter(r[4] for r in hd), 'selecting files', len(picks), collections.Counter(map(area, picks)))
print('FAIL' if bad else 'PASS', *bad, sep='\n')
sys.exit(bool(bad))
```
