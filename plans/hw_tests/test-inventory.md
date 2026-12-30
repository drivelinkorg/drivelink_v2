# Hardware test inventory

Every hardware-related test at `d5d388d0`, including manual, deferred and
documentation-only ones. Overlap classes are in the
[redundancy audit](redundancy-audit.md); finding IDs in [findings](findings.md).

**How to read it**

- Each group states the fields its members share; tables hold what differs.
- **Kind:** *case* is one check, *param* a parameterized case, *suite* a group,
  *procedure* steps a person follows.
- **Auto:** `U` unattended, `P` partial (a person at some stage), `M` manual.
- **Time** is the median of the retained runs (`C:/hil/state`, 2026-12-08 to
  2026-12-27), pytest call only. `–` means no retained timing.
- **vdev** says whether the same body also runs against vdev in CI.

## A. S3 main, HIL runner, bare board

Shared fields: controller ESP32-S3; transport CH343 UART; nothing wired;
execution `tools/hil.py run` or direct pytest; standing pin approval; evidence
in the run folder (`report.json`, CLI transcript, per-case files); selected by
suite or by `AFFECTED_RULES` (`tools/hil.py:73`); restores the saved layout.
All are `U`. Source folder `host/test/hil/`.

### A1. Normal image (`bare`, `bare-bench`, `nightly`; again on `generic` in `nightly`)

| ID | Case | Kind | Verifies | Wraps | Pins | vdev | Time s |
|---|---|---|---|---|---|---|---|
| S3-01 | `test_core.py::test_hardware_smoke` | case | Core config, mocks, save, reboot through the CLI | `hardware_smoke.py` | – | yes | 11.8 |
| S3-02 | `test_core.py::test_smoke_protocol_firmware` | case | Diag and time protocol answer | `smoke_protocol_firmware.py` | – | no | 1.1 |
| S3-03 | `test_core.py::test_smoke_core_firmware` | case | Raw core frames, layout, save, reboot | `smoke_core_firmware.py` | – | no | <9 |
| S3-04 | `test_core.py::test_smoke_safety_firmware` | case | Arm, disarm, timeouts, faults on a mock | `smoke_safety_firmware.py` | – | no | <9 |
| S3-05 | `test_core.py::test_smoke_sources_firmware` | case | Link command sources, link timing with 0 and 16 values | `smoke_sources_firmware.py` | – | no | 78.7 |
| S3-06 | `test_identity.py::test_identity` | case | Name, device ID, SAVE, REVERT | `identity_smoke.py` | – | yes | 19.4 |
| S3-07 | `test_capture.py::test_capture_mock` | case | Capture on a mock | `capture_smoke.py` | – | yes | 22.6 |
| S3-08 | `test_testgen.py::test_testgen_mock` | case | Test generator on a mock | `testgen_smoke.py` | – | yes | 22.4 |
| S3-09 | `test_motor.py::test_motor_mock` | case | Cascade, limits, command timeout on a mock | `motor_smoke.py` | – | yes | 29.5 |
| S3-10 | `test_motor.py::test_motor_real_no_motor` | case | MCPWM and PCNT module paths with no motor | `motor_smoke.py` | `pwm dir enc_a enc_b` | no | 12.5 |
| S3-11 | `test_motor.py::test_motor_pool` | case | Timer/channel allocation across 14 pins | `motor_smoke.py` | pool of 14 | no | 16.8 |
| S3-12 | `test_servo.py::test_servo_real_no_servo` | case | LEDC servo path, slew, park | `servo_smoke.py` | `servo` | no | 35.8 |
| S3-13 | `test_servo.py::test_servo_pool` | case | Servo channel allocation | `servo_smoke.py` | pool of 9 | no | 19.0 |
| S3-14 | `test_imu.py::test_imu_missing_sensor` | param ×2 | Absent BNO055 and MPU6050 are reported; loops stay on time | `imu_smoke.py` | `imu_sda imu_scl` | no | 18 each |
| S3-15 | `test_aux.py::test_aux_bus_bench` | case | Aux bus creation, no peer, teardown | `aux_bus_bench.py` | 9 aux pins | no | 21.0 |
| S3-16 | `test_conformance.py::test_conformance_pinless` | case | Every pinless type: bounds, refusals, persistence, actions | `_conformance.py` | – | yes | 54.2 |
| S3-17 | `test_conformance.py::test_conformance_gpio` | case | The same for GPIO types | `_conformance.py` | pool | no | 45.2 |
| S3-18 | `test_loop_affinity.py::test_loop_affinity` | case | Loop placement | `loop_affinity_smoke.py` | – | yes | 16.8 |
| S3-19 | `test_loop_affinity.py::test_stacks` | case | Placement plus stack floor and baseline | `loop_affinity_smoke.py` | – | no | 52 |
| S3-20 | `test_link.py::test_link_rate_trial` | case | Rate trial, confirm, revert | `link_probe` | – | yes | <9 |
| S3-21 | `test_time.py::test_time_sync` | case | Clock model over 180 s | `time_smoke.py` | – | yes (shorter) | 180.5 |
| S3-22 | `test_ota.py::test_ota_bench` | case | OTA campaign on real flash | `ota_smoke.py` | – | simulated twin | 63 |
| S3-29 | `test_model_parity.py::test_model_parity` | case | vdev's models against the bare board: SPI clocks, encoder filter cap, missing IMU | `model_parity.py` | `aux_sclk aux_mosi aux_miso aux_cs0 aux_sda aux_scl enc_a enc_b` | yes | – |

S3-22 needs `--ota-baseline` and `--ota-candidate`. The runner never builds
them, so ordinary runs defer it (HWT-24).

### A2. Bench image (`bare-bench`, `nightly`)

The bench overlay adds `BenchCrash` and `BenchStall`.

| ID | Case | Kind | Verifies | vdev | Time s |
|---|---|---|---|---|---|
| S3-23 | `test_core.py::test_smoke_core_safe_mode` | case | Crash loop enters safe mode | no | 9.1 |
| S3-24 | `test_core.py::test_smoke_safety_bench` | case | Loop stall disarms | no | <9 |
| S3-25 | `test_core.py::test_smoke_safety_wdt` | case | Watchdog reset and crash record | no | 13.9 |
| S3-26 | `test_motor.py::test_motor_mock_stall` | case | Stall monitor cutoff on a motor mock | yes | 32.7 |
| S3-27 | `test_loop_affinity.py::test_stacks_bench` | case | Stack floor of the bench image | no | 52 |

### A3. UART HIL app (`nightly` only)

| ID | Case | Kind | Verifies | Time |
|---|---|---|---|---|
| S3-28 | `test_uart_comm.py`, 22 cases from `firmware/test/uart_comm/pytest_uart_comm.py` | suite | The UART transport component alone: echo, CRC, resync, bursts, streams | 1–2 s for all 22; the image switch costs more |

## B. S3 main, wired RP2350 fixture

Shared fields: suite `fixture` or `nightly`; Harness v1; `bench.lock` then
`fixture.lock`; `U` once the harness is qualified; source
`host/test/hil/test_fixture.py`; evidence includes raw captures. Bench-only.

| ID | Case | Verifies | Time s |
|---|---|---|---|
| S3-F1 | `test_fixture_self_qualification` | The fixture's own loopback | <9 |
| S3-F2 | `test_fixture_pwm` | Motor PWM frequency and duty | 15.5 |
| S3-F3 | `test_fixture_servo` | Servo pulse width and period | 21.7 |
| S3-F4 | `test_fixture_reversal` | DIR change against PWM | <9 |
| S3-F5 | `test_fixture_disarm` | Output cutoff time after DISARM | <9 |
| S3-F6 | `test_fixture_watchdog` | Output cutoff after command loss | <9 |
| S3-F7 | `test_fixture_encoder` | Quadrature count, glitch filter | 15.9 |
| S3-F8 | `test_fixture_cross_clock` | Device time against the fixture clock | 8.8 |
| S3-F9 | `test_fixture_stall_recovery` | Stall, then EN reset by the fixture (bench image) | <9 |

## C. H723 main, HIL runner

Shared fields: controller STM32H723; transport USB CDC; `bench-h723.lock`; image
`normal`; flash by OTA, DFU fallback; execution `hil.py run --board h723`.

| ID | Case | Kind | Verifies | Needs | Auto | Time s |
|---|---|---|---|---|---|---|
| H7-01 | `test_h723.py::test_h723_cdc` | case | CDC identity, 100 pings | – | U | <1 |
| H7-02 | `test_h723.py::test_h723_time` | param ×2 | Clock model over 180 s, idle and under traffic; 0 overruns | – | U | 181.4 / 185.2 |
| H7-03 | `test_h723.py::test_h723_stack` | case | Stack floor and baseline, heap record | – | U | 0.7 |
| H7-04 | `test_conformance.py::test_conformance_pinless` | case | As S3-16; the only case shared by both boards | – | U | 56.1 |
| H7-05 | `test_h723_pins.py::test_h723_motor_no_motor` | case | TIM PWM and encoder module paths | Declared unconnected pins | U | 15.6 |
| H7-06 | `test_h723_pins.py::test_h723_shared_timer` | case | Timer sharing, conflicts and refusals | Declared unconnected pins | U | 13.3 |
| H7-F1–F9 | `test_h723_fixture.py`, 9 cases | suite | Self-qualification, PWM, servo, shared timer, reversal, disarm, watchdog, encoder, cross clock | Fixture, `--confirm-pins` | P (approval per run) | 11–72 |
| H7-R1 | `test_h723_fixture_qual` | case | NRST resets, LED decodes | Fixture reset and LED | U | ~11 |
| H7-R2 | `test_h723_install_reset` | param ×3 | Install interrupted at 15, 50, 85 % | same | U | 109.5 / 56.4 / 62.8 |
| H7-R3 | `test_h723_unconfirmed_rollback` | case | Unconfirmed image rolls back | same | U | 38.4 |
| H7-R4 | `test_h723_rollback_reset` | param ×2 | Rollback interrupted at 20, 65 % | same | U | 43.5 / 36.6 |
| H7-R5 | `test_h723_erased_app_hold` | case | Erased app holds; double NRST reaches DFU | same, DFU | U | 57.2 |
| H7-R6 | `test_h723_startup_hold` | param ×2 | Fault and hang holds after 3 starts | same, DFU | U | 73.1 / 84.3 |
| H7-R7 | `test_h723_install_time_capacity` | case | Near-capacity install time | same | U | 97.9 |

R cases: `test_h723_recovery.py`, logic in `bench/h723_recovery.py`, suites
`recovery` and `nightly-recovery`, selected for loader, update and reset changes
(`H723_RECOVERY_AFFECTED`, `tools/hil.py:164`).

## D. Wired aux harness, `host/test/aux_hil_bench.py`

Shared fields: a script outside pytest and `hil.py`; `--case NAME --transport
spi|i2c --main s3|h723`; never selected by changed paths; per-run approval;
**all are `P`** because `verify_wiring` prompts on every wired run (line 1441) and
`checkpoint` refuses a non-TTY (line 233); own `report.json` without start and end
times; own recovery file; 10 MHz SPI, 400 or 100 kHz I2C.

| ID | Case | Verifies | Transport | Mains | Aux | Extra human or equipment steps |
|---|---|---|---|---|---|---|
| AX-01 | `bare` | Bare bus check before wiring | both | S3, H723 | none | Confirm pins free |
| AX-02 | `steady` | 10,000 clean exchanges, counters, stacks | both | S3, H723 | S3; F411 with H723 | – |
| AX-03 | `hello` | First-contact order on the wire | both | S3, H723 | S3; F411 SPI | Logic capture |
| AX-04 | `reset` | Aux reset, record rate limit | both | S3, H723 | S3; F411 SPI | 2 button presses, capture |
| AX-05 | `reject` | Refused configuration | both | S3, H723 | S3 | Capture |
| AX-06 | `closed-loop` | Disarmed closed loop, full telemetry, 3072/4096 B stack | both | S3, H723 | S3; F411 SPI | Meter check at the end |
| AX-07 | `motor` | Powered closed loop | SPI | S3, H723 | S3 | Motor, supply, cutoff |
| AX-08 | `servo` | Servo output on an aux | both | S3 | S3 | Servo, capture |
| AX-09 | `reversal` | Lost zero command at reversal | SPI | S3 | S3 | Capture and injected fault |
| AX-10 | `link-loss` | Bus isolated | both | S3, H723 | S3; F411 SPI | Cut by hand, capture |
| AX-11 | `request-cut` | Request path open | both | S3, H723 | S3 | Cut by hand, capture |
| AX-12 | `watchdog` | Commands stop | both | S3, H723 | S3; F411 SPI | Capture |
| AX-13 | `sda-held`, `sda-release`, `scl-held`, `i2c-abort` | Stuck-bus recovery | I2C | S3, H723 | S3, F411 | Hold lines by hand, capture |
| AX-14 | `peer` | Address and strap handling | I2C | S3, H723 | S3, F411 | Straps, capture |
| AX-15 | `pair` | Two aux on one bus | I2C | H723 | F411 + S3 | Buttons and line taps |
| AX-16 | `boot` | Bootloader handoff after power-up and NRST | both | H723 | F411 | Power cycle, NRST |
| AX-17 | `hold` | Missing record holds the bootloader | both | H723 | F411 | 2 DFU flashes |
| AX-18 | `update` | Aux OTA through the main, 2 interrupted updates | both | H723 | F411 | Timed NRST ×2 |
| AX-19 | `recover` | Aux ROM recovery through the main | both | H723 | F411 | DFU erase, cable swap, BOOT0 timing, meter ×3 |
| AX-20 | `agent`, `ros` | Aux through the agent or ROS | agent both; ROS SPI | S3 | S3 | WSL lending, `remote.json` by hand |

## E. Other bench scripts and firmware-side test programs

| ID | Program | Verifies | Hardware | Auto | Notes |
|---|---|---|---|---|---|
| BX-01 | `aux_bus_bench.py` | Bare aux bus paths on either main | Bare main | U on S3 (S3-15); P on H723 | H723 only through the script; feedback [#494](https://github.com/drivelinkorg/drivelink_v2/issues/494) |
| BX-02 | `pin_drive_bench.py main-bare` | Pin drive registers, live and after reboot | S3 by JTAG, H723 by ST-Link | U after approval | Only committed ST-Link user |
| BX-03 | `pin_drive_bench.py aux-drive` | The same on a wired H723 + aux | ST-Link per STM32 | P | Prompts at lines 695, 706 |
| BX-04 | `pin_drive_bench.py f411-boot` | F411 bootloader with changed drive | H723 + F411 | P | |
| BX-05 | `pin_drive_bench.py read-regs` | One register dump | ST-Link or JTAG | U | A tool, not a test |
| BX-06 | `h723_uart_bench.py` steps b2–b8 | UART host link: switch, all rates, OTA, K1 gesture, stacks | H723 + S3's CH343 + fixture | P (b6 needs K1) | Holds three locks |
| BX-07 | `hil/h723_conformance.py` | Same as H7-04 without pytest | Bare H723 | U | Duplicate entry point |
| BX-08 | `smoke_h723_cdc.py --reconnect` | CDC across a bus reset | Bare H723 | P | Base form is H7-01 |
| BX-09 | Startup images `selftest`, `starve`, `late-start`, `tim5-stall`, `crash` | NOR, KV, timers, watchdog attribution, crash record | Bare H723 | M | Read by LED code; [bench.md](../../docs/bench.md#startup-test-images) |
| BX-10 | F411 `--startup-test hang` | IWDG reset of the aux app | Bare F411 | M | DFU by buttons |
| BX-11 | USB-loss DISARM by `pnputil` | Disarm on suspend or reset | Bare H723 | P | multi_controller/D-114; admin rights |
| BX-12 | `link_probe` by hand | Link trials, pin trials | S3 or H723 | P | Rate part is S3-20 |
| BX-13 | Module smokes run directly | As group A | S3 | U/P | Same code as the pytest wrappers |
| BX-14 | `tools/jtag.py` tasks, backtraces | S3 debug | S3 native USB | U on a bare board | Diagnostic, not a test |

## F. GUI, agent and ROS tests that need a device

Not in any suite, selection rule or inventory check. The GUI tests are QtTest
functions enabled by `DRIVELINK_GUI_BENCH_*` variables.

| ID | Test | Verifies | Hardware | Auto |
|---|---|---|---|---|
| GU-01 | `benchBoard`, `benchDeviceSettings`, `benchLinkTrial`, `benchOta` (`test_backend.cpp:1732, 2245, 2809, 1680`) | GUI backend on a real link; OTA; link trial | Bare board | U once started with variables |
| GU-02 | `benchDrive`, `benchMonitor` (`test_drive.cpp:318`, `test_monitor.cpp:959`) | Pin drive editor, monitor | Bare board | U once started |
| GU-03 | `benchCommand`, `benchTune`, `benchIdentify` (`test_monitor.cpp:1081`, `test_tune.cpp:1869, 2013`) | Commands, tuning, plant identification | Motor | P, deferred |
| GU-04 | `benchCalibration` (`test_panels.cpp:840`) | BNO055 calibration panel | BNO055 | P, deferred |
| GU-05 | `benchRemote`, `benchDiscovery` (`test_remote.cpp:278, 566`) | GUI through an agent; mDNS | Agent + board, second machine | P |
| AG-01 | `deploy_check.py` | Agent packages with systemd and a device | WSL or Pi + board | P |
| RO-01 | `ros_state_check.py`, `ros_command_check.py`, `ros_bringup_check.py` | ROS states, commands, bring-up | Robot on stands, motors, IMU | M (operator prompts) |

## G. Deferred and documentation-only checks

51 files in [plans/hardware-checks](../hardware-checks/README.md)
(`tools/hwchecks.py list`), grouped by what blocks them:

| Blocker | Checks |
|---|---|
| Fixture work (aux bus tap and faults) | `aux-fixture-timing`, `f411-aux-timing`, `h723-aux-fault-injection` |
| Bench time and rewiring only | `aux-closed-loop-disarmed`, `f411-aux-i2c-recovery`, `h723-s3-aux-shared-runtime`, `s3-main-aux-pair`, `q1-lint-script-paths`, `q2b-frames-diag-and-aux`, `q4-h723-aux-links`, `q4-s3-generic-and-uart-app`, `s3-fixture-suite`, `s3-interrupted-runs` |
| ST-Link could help | `h723-loop-starvation`, `h723-loader-hardware`, `h723-loader-pairing`, `h723-runner-recovery`, `h723-blank-nor-and-iwdg` ([assessment](stlink-assessment.md)) |
| Wiring or a cable | `f411-recovery-wired-boot0`, `h723-install-power-cut`, `s3-main-aux-i2c-400khz`, `uart-pin-change` |
| Scope | `aux-scope-waveforms`, `servo-pulse-details` |
| Motor or servo | `motor-*` (3), `aux-powered-*` (2), `gui-motor-*` (3), `servo-motion` |
| Sensor | `bno055-*` (3), `gui-bno055-calibration`, `mpu6050-breakout` |
| Pi or robot | `pi-*` (6), `ros-*` (3) |
| Other board | `h723-other-nor`, `s3-r2-and-no-psram` |
| Scheduled bench | `s3-scheduled-nightly`, `two-board-dispatch` (their purpose changes if schedules are retired) |

## H. Software tests of the hardware tooling

They need no board and stay in CI:

- `tools/tests/hil`, `host/test/hil/tests`, `host/test/bench/tests`
  (check `hil-unit`): runner, harness, library, recovery logic against fakes.
- `test_aux_hil_bench.py`, `test_aux_bus_bench.py`, `test_h723_uart_bench.py`,
  `test_pin_drive_bench.py`: the bench scripts.
- `host-hil-vdev-aux`, `-motor`, `-signals`, `-core`: the HIL cases on vdev,
  including the vdev-only ones (`test_aux_vdev`, `test_aux_closed_loop_vdev`,
  `test_aux_update_vdev`, `test_ota_simulated`, `test_servo_vdev`).
- CI builds of every firmware image, the UART test app and the fixture.
- `drivelink-hil-ops/tests/test_hil_workflow.py`: the private workflow's helper.
