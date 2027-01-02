# Host tests

Test programs for the host tools: unit tests, integration tests against
[drivelink-vdev](../vdev/README.md), smoke scripts for vdev or a board, bench
scripts and checks of the installed packages. The superbuild adds this folder
to CTest; most scripts also run by hand.

| Folder | Holds |
|---|---|
| [bench/](bench/README.md) | Python library the scripts share: CLI calls, vdev processes, polling, layout recovery, inventory, locks and the fixture client |
| [hil/](hil/README.md) | pytest suite that runs against vdev and against a bench board |
| `fixtures/` | Recorded CLI output for `cli_replay.py` |

## How each group runs

| Group | Runs with | Needs |
|---|---|---|
| Unit and offline tests | CTest | Nothing |
| Integration | CTest | vdev, which each test starts itself |
| Smoke scripts | CTest on vdev through `integration.py` or `hil/`, by hand on a board | See [Smoke scripts](../README.md#smoke-scripts) |
| Bench scripts | By hand | Bench hardware and the [bench instructions](../../docs/bench.md) |
| ROS checks | By hand | A sourced ROS 2 install and the DriveLink workspace |
| Package checks | `tools/validate.py`, CI or by hand | See [Package checks](#package-checks) |

Run every CTest from the superbuild with `ctest --preset linux` (or the
Windows preset), or one with
`ctest --preset linux -V -R '^host-link$' --no-tests=error`.
`python tools/validate.py --only host-linux` (`host-win` on Windows) builds and
runs them as the gate does.

## Unit and offline tests

| CTest | Program | Covers |
|---|---|---|
| `host-unit` | `host_tests` (doctest: `test_*.cpp` except `test_async.cpp`, `test_thread_exit.cpp` and `test_vdev_link.cpp`) | libdrivelink's client, time, tuning, OTA, aux update, model, ports, link, agent wire and discovery code; configuration files, planning, the allocation solver and the CLI's plan report |
| `host-vdev-unit` | `vdev_tests` (`test_vdev_link.cpp`) | What stands between vdev's socket and the device's own link: the frames that a scenario loses, the Boot event that vdev loses, and the buffers under the real `Link`. `san-thread` runs it too |
| `host-concurrency` | `host_concurrency_tests` (`test_async.cpp`, on MinGW also `test_thread_exit.cpp`), run alone | The async client under stress, and on MinGW that a service thread leaves no `thread_local` object to destroy. The nightly check `san-thread` runs it with the [thread sanitizer](../../docs/development.md#sanitizers-githubworkflowssanitizersyml) |
| `host-vdev-models` | `vdev_model_tests` (doctest: `test_vdev_models.cpp`, `test_vdev_spi.cpp`) | [vdev](../vdev/README.md)'s peripheral models with the firmware's own adapters: each rule of `model_rules.hpp` on its board, the motor plant, the simulated SPI aux and the IMU. The nightly check `san-thread` runs it with the thread sanitizer |
| `host-older-core` | `older_core_integration.py` | On vdev: the update of a device with core v12, its rollback and what is refused; a confirm held back for a lost configuration and for a failed module |
| `host-update-unit` | `update_tests` (doctest: `test_update*.cpp`) | The [update library](../update/README.md) without a network: the vectors of RFC 8032 and of the channel index, versions, single images, the kept index, one table of compatibility cases for all controllers, DFU against fake H723 and F411 boards (cuts, protected flash, wrong chips, unfinished updates), and which version of the app is offered and what an installed copy says about itself |
| `host-update` | `update_integration.py`, `update_probe` | The same library against a server on this PC that cuts, stalls, sends too much and redirects; its cache with several programs at once; package zips, damaged ones too; and each record read as `tools/package_record.py` reads it |
| `host-app-setup` (Windows) | `app_update_smoke.py`, `update_probe`, `app_stand_in` | Real installations of small setups made from the [installer script](../gui/installer/README.md), each with an `AppId` and a folder of its own: an update, going back, a third version, a killed installation, and the refusal while DriveLink runs. The one for all users runs only as administrator, as in CI. Needs Inno Setup 6 |
| `host-cli-replay` | `cli_replay.py` | The CLI's output and parsing against a scripted peer, `disarm` against one that never answers GET_INFO, and the refusals of ones with other core versions (both on Linux also over a PTY) |
| `host-bench-lib` | `bench/tests` (unittest) | The bench library |
| `host-hil-harness-unit` | `hil/tests` (pytest) | The HIL harness |
| `host-aux-bus-bench-script`, `host-aux-hil-bench-script`, `host-h723-uart-bench-script`, `host-pin-drive-bench-script`, `host-swd-bench-script` | `test_aux_bus_bench.py`, `test_aux_hil_bench.py`, `test_h723_uart_bench.py`, `test_pin_drive_bench.py`, `test_swd_bench.py` | The bench scripts of those names, against fakes |

## Integration against vdev

| CTest | Script and probe | Covers |
|---|---|---|
| `host-integration` | `integration.py` | The CLI against a vdev process, including the loop placement, capture, test generator, OTA, motor and time smoke scripts |
| `host-cli-commands` | `cli_commands.py` | The CLI commands that no other test here runs (`factory-reset`, `reboot-to-loader`, `ota-confirm`), `testgen-wait` on a running test, and the messages of most refusals of wrong arguments or options, none of which may arm. Also that `app update` refuses a copy that no setup installed |
| `host-hil-vdev-aux`, `-motor`, `-signals`, `-core` | [hil/](hil/README.md) with `--target vdev` | The HIL suite as the S3, in four parts; a file that no part names in `CMakeLists.txt` runs in `-core`. It also runs most smoke scripts, and is the only CTest for the identity, IMU, servo and aux ones and for the raw ones in `firmware/test/uart_comm/`, which speak to vdev over TCP |
| `host-hil-vdev-h723`, `-h723-motor` | The same with `--vdev-board h723` | The cases that depend on the board, on vdev as an H723, in two parts |
| `host-model` | `model_integration.py`, `model_probe` | The public snapshot consumer |
| `host-async` | `async_integration.py`, `async_probe` | The async client on a real core |
| `host-link` | `link_integration.py`, `link_probe` | Link trials and baud detection, over TCP and on Linux also a PTY |
| `host-config-apply` | `config_apply_integration.py`, `config_apply_probe` | The configuration apply API |
| `host-firmware-cli` | `firmware_cli_integration.py`, `drivelink-cli-test` | `versions` and the `firmware` commands with a signed list on this PC: a main and its aux as one set, backup and restore, refusals, files, an aux recovery, an older device, a held back confirm, a lost connection and, on Linux, Ctrl+C |
| `host-firmware-cable` | `cable_cli_integration.py`, `fake_rom.py`, `drivelink-cli-test` | `find --port`, `recover --port` and `install --cable` against a fake ROM loader of an ESP32-S3: blank board, update, full erase, refusals, an aux, wrong parts, a lost port and a stop in each part, the buttons and, on Linux, a pseudo terminal |
| `host-firmware-dfu` | `dfu_cli_integration.py`, `fake_dfu_board.cpp`, `drivelink-cli-test` | The same for an STM32 in its USB loader, on a fake H723 and F411: blank board, update, a pulled cable, refusals, the Windows driver, and an H723 that vdev sends to its loader |
| `host-no-efuse-writer` | `no_efuse_writer.py` | No built program contains code that can burn an eFuse |
| `host-config-cli` | `config_cli_integration.py` | Declarative configuration through the CLI |
| `host-config-plan` | `config_plan_integration.py` | Offline and connected planning through the CLI |
| `host-planning` | `planning_integration.py`, `planning_probe` | The shipped planning catalogue against vdev discovery |

- **Probes** are small consumers of the public libdrivelink API. Their TSV
  output is a test protocol, not a CLI format. `model_probe ENDPOINT` is
  read-only: it loads and reloads the device snapshot, also on a board.
  `async_probe` and `link_probe` also run on a board
  ([library checks](../../docs/development.md#library-checks)).
- **Environment.** [TestEnv.cmake](../cmake/TestEnv.cmake) sets the vdev
  variables for every test here: no fsync, a trace file for each run and, on
  Windows, a raised priority.
- **Helpers.** `ota_fixture.py` builds the non-executable OTA and aux images for vdev;
  never flash them. `ota_cli_failure.py` and `testgen_cli_failure.py` put a
  frame proxy in front of vdev to lose replies (`frame_proxy.py` reads the
  frames). `raw_connection.py` sends vdev single frames that the CLI cannot send, broken ones too, and reads its events. C++ tests share the scripted TCP peer (`peer.hpp`) and the model
  type builders (`model_types.hpp`).
- **Generated.** `tools/handbook/catalog.py` writes
  `handbook_module_types.json`, the module types `integration.py` expects vdev
  to register.

## Smoke scripts

Usage, requirements and first-run rules of each script are in
[host/README.md](../README.md#smoke-scripts).

| Script | Exercises |
|---|---|
| `hardware_smoke.py` | The CLI on a bare main board |
| `identity_smoke.py` | Name, device ID, SAVE and REVERT |
| `motor_smoke.py` | Cascade controller on mocks or a real motor and encoder |
| `imu_smoke.py` | `imu.i2c` on vdev's simulated sensors or a real IMU |
| `servo_smoke.py` | `actuator.servo_pwm` |
| `aux_smoke.py` | Aux types on vdev's plant, over `bus.sim` |
| `aux_spi_smoke.py` | Its raw I/O and link loss over the real `bus.spi` on vdev; a module of the HIL suite, with no command line |
| `aux_update_smoke.py` | Aux firmware updates on vdev |
| `aux_bus_bench.py` | SPI and I2C masters with no aux connected |
| `model_parity.py` | What vdev's models and the bare boards must agree on; a module of the HIL suite, with no command line |
| `capture_smoke.py` | Capture |
| `testgen_smoke.py` | Test generator |
| `ota_smoke.py` | OTA campaign |
| `older_core_smoke.py` | The update from the released v0.3.2 (core v12); in QEMU |
| `loop_affinity_smoke.py` | Loop placement |
| `time_smoke.py` | Clock model |
| `link_loss.py` | Read-only: how often a CLI call over a real serial link is slow, and what the board's link counters say about it |

A new smoke script uses the [bench library](bench/README.md) for CLI calls,
readiness polling, vdev processes, layout recovery, task-stats queries and
evidence.

## Bench scripts

| Script | Exercises |
|---|---|
| `aux_hil_bench.py` | Two boards, a main and an aux, on SPI or I2C. Read [docs/bench.md](../../docs/bench.md) before connecting outputs |
| `h723_uart_bench.py` | The H723's UART host link through the S3 devkit; it drives pins and needs `--confirm-pins` |
| `pin_drive_bench.py` | Hardware pin-drive register checks (ST-Link SWD on H723/F411 and USB-JTAG on ESP32-S3), compensation-cell checks, and F411 bootloader updates; drives pins and needs `--confirm-pins` |
| `swd_bench.py` | The ST-Link probes: which board each reaches, read and flash errors over speed, and what a halt does. Unloaded boards only |

`python tools/hil.py run TARGET GROUP...` runs the [hardware tests](hil/README.md) of a bench board,
and `list` shows them. Those that use a harness need the user's `confirm NAME`
([wiring confirmation](../../docs/bench.md#wiring-confirmation)); the scripts above keep their own questions.

## ROS checks

These run the installed `drivelink_hardware` plugin in `ros2_control_node`
behind `drivelink-agent`. Each script's docstring has its setup and pass
criteria; `ros_checks.py` holds what they share. CI runs only the bringup
check. After a change to these files, run each with `--mock`.

| Script | Does |
|---|---|
| `ros_state_check.py` | Checks the state interfaces and commands nothing. The robot is on stands: you turn wheels by hand and tilt it |
| `ros_command_check.py` | **Moves the motors.** The robot must be on stands, wheels off the ground |
| `ros_bringup_check.py` | Runs the example launch against vdev (`--mock`) or a prepared robot |

## Package checks

| Script | Checks |
|---|---|
| `install_smoke.py` | A consumer that uses only `find_package` builds against the installed exports; part of the `host-win` and `host-linux` checks |
| `installed_packages_smoke.py` | The `.deb` packages installed, upgraded, removed and purged, as root in a clean container |
| `ubuntu_update_smoke.py` | DriveLink's own updates on Ubuntu with the real dpkg, apt and polkit: another version, channel or source, going back, refusals and the password prompt in a terminal, as root in a clean container |
| `app_release_smoke.py` | The installer of a build updates the real programs to a newer build, goes back and repairs a killed installation, per user and for all users. It refuses a PC that has a DriveLink; its docstring says how to run it there with test setups |
| `installed_gui_smoke.py` | The installed GUI on every screen, on Windows or Ubuntu, against vdev or a board. It adds mock modules only: never run it with motors or sensors attached |
| `apt_repo_smoke.py` | The signed apt repository, used as a user would, as root |
| `deploy_check.py` | The agent packages on a systemd host with a device, as root |
