# Agent docs index

Every agent doc in the repository, one line each, so the right file can be
found without a search. Agent docs are the Markdown outside `guide/`: the
rules, specifications and READMEs that change with the code. The user guide
and the Engineering Handbook under `guide/` are for people; don't read them
during development, implementation, debugging or review
([agent workflow](agent-workflow.md#hard-rules)).

`python tools/agent_docs.py check` (the `docs` check) fails when an agent doc
is missing here: add its line in the section it belongs to, or link a folder
that holds it.

## Information hierarchy

1. The root [CLAUDE.md](../CLAUDE.md): repository rules and the "Read for
   the task" table.
2. Area `CLAUDE.md` files: the area's rules, read along the path to the file
   being edited.
3. `docs/`: cross-area specifications (protocol, development, bench) and
   generated references.
4. Component READMEs: the component's contracts, source map and
   constraints.
5. `plans/`: initiative state, read when the task belongs to one.

A lower level adds detail and never contradicts a higher one; the code wins
over all of them.

## Writing agent docs

- Current facts only: no "added in phase X", no procedures of finished work.
  Git keeps the history (handbook/D-18).
- One rule in one place: rules in the nearest `CLAUDE.md`, contracts and the
  source map in the component README, cross-area specifications in `docs/`.
  Elsewhere, a link.
- A component has one README, in short bullets, with these sections in this
  order when they apply: purpose (one or two sentences), contracts, source map,
  constraints (real-time, memory, platform), tests, links (handbook/D-49).
- A rewrite keeps the meaning of every contract, safety rule, numeric limit,
  error code and ordering rule. `python tools/agent_docs.py compare <rev>`
  lists what it lost (handbook/D-48).
- Nothing leaves an agent doc because the Engineering Handbook explains it too
  (handbook/D-14).

## Rules (`CLAUDE.md`)

`AGENTS.md` next to each is a symlink to it.

- [CLAUDE.md](../CLAUDE.md): repository rules, the reading table, CI and
  bench constraints.
- [firmware/CLAUDE.md](../firmware/CLAUDE.md): firmware rules.
- [firmware/components/CLAUDE.md](../firmware/components/CLAUDE.md):
  component rules.
- [firmware/platforms/esp_idf/uart_comm/CLAUDE.md](../firmware/platforms/esp_idf/uart_comm/CLAUDE.md):
  UART transport rules.
- [firmware/targets/esp32s3/main/CLAUDE.md](../firmware/targets/esp32s3/main/CLAUDE.md):
  ESP32-S3 startup rules.
- [firmware/test/CLAUDE.md](../firmware/test/CLAUDE.md): firmware test
  rules.
- [aux_controller/CLAUDE.md](../aux_controller/CLAUDE.md): aux controller
  rules.
- [protocol/CLAUDE.md](../protocol/CLAUDE.md): shared wire library rules.
- [host/CLAUDE.md](../host/CLAUDE.md): host rules.
- [host/agent/CLAUDE.md](../host/agent/CLAUDE.md): `drivelink-agent`
  rules.
- [host/gui/CLAUDE.md](../host/gui/CLAUDE.md): GUI rules.
- [host/libdrivelink/CLAUDE.md](../host/libdrivelink/CLAUDE.md):
  libdrivelink rules.
- [host/ros/drivelink_hardware/CLAUDE.md](../host/ros/drivelink_hardware/CLAUDE.md):
  ROS hardware plugin rules.
- [fixture/CLAUDE.md](../fixture/CLAUDE.md): HIL fixture rules.
- [guide/CLAUDE.md](../guide/CLAUDE.md): guide writing rules (for `/guide`
  sessions only).
- [guide/src/content/docs/handbook/CLAUDE.md](../guide/src/content/docs/handbook/CLAUDE.md):
  Engineering Handbook writing rules (for `/guide` sessions only).

## Specifications (`docs/`)

- [README.md](../README.md): the project overview (repository root).
- [architecture.md](architecture.md): system boundaries between device,
  host and aux.
- [development.md](development.md): build, validation, CI and bench
  commands; toolchain locations.
- [setup.md](setup.md): setting up a new development PC.
- [cloud.md](cloud.md): Claude cloud sessions: what works there, CI's images,
  GitHub over REST.
- [agent-workflow.md](agent-workflow.md): skills, initiatives, phases, the
  PR record, review.
- [adding-a-module.md](adding-a-module.md): adding a module type.
- [adding-a-target.md](adding-a-target.md): adding a main-controller
  target.
- [bench.md](bench.md): bench setup, ports, wiring and recovery.
- [qemu.md](qemu.md): the ESP32-S3 images in Espressif's QEMU: running the smoke
  tests, reading a failure, moving the pin, what a pass doesn't show.
- [renode.md](renode.md): the STM32H723 loader and app in Renode: the update and
  recovery scenarios, our models, reading a failure, what a pass doesn't show.
- [pi-setup.md](pi-setup.md): links for setting up a Raspberry Pi.
- [settings.md](settings.md): generated build, boot and runtime settings.
- [platforms.md](platforms.md): generated platform capabilities, images and module catalog.
- [boards/](boards/): one page per board configuration (pins and
  resources), with an index.

### Protocol (`docs/protocol/`)

- [framing.md](protocol/framing.md): the link layer.
- [registry.md](protocol/registry.md): MSG_TYPEs and stream channels
  (generated).
- [definitions.md](protocol/definitions.md): `protocol/defs/` and the
  generator.
- [core.md](protocol/core.md): the core protocol.
- [diag.md](protocol/diag.md): the diagnostic protocol.
- [diag-codes.md](protocol/diag-codes.md): every diagnostic code
  (generated).
- [time.md](protocol/time.md): the time protocol.
- [ota.md](protocol/ota.md): OTA.
- [aux-update.md](protocol/aux-update.md): updates of an aux controller through
  its main.
- [imu.md](protocol/imu.md): IMU modules.
- [aux-link.md](protocol/aux-link.md): the aux link protocol.
- [agent.md](protocol/agent.md): the agent protocol.
- [types/](protocol/types/): one page per module type (generated).

### Decision logs (`docs/decisions/`)

- [decisions/README.md](decisions/README.md): how to generate the local
  decision index, including the files that cite each decision.
- [decisions/](decisions/): the frozen decision logs of finished
  initiatives, kept verbatim (`multi_controller.md`, `handbook.md`).

## Firmware

- [firmware/README.md](../firmware/README.md): targets and layout.
- [firmware/components/bus_master/README.md](../firmware/components/bus_master/README.md):
  master bus interfaces.
- [firmware/components/cascade/README.md](../firmware/components/cascade/README.md):
  cascade control.
- [firmware/components/core/README.md](../firmware/components/core/README.md):
  the firmware core.
- [firmware/components/core_os/README.md](../firmware/components/core_os/README.md):
  OS adapters.
- [firmware/components/core_os/backend/littlefs/README.md](../firmware/components/core_os/backend/littlefs/README.md):
  the littlefs KV adapter.
- [firmware/components/diag/README.md](../firmware/components/diag/README.md):
  diagnostics.
- [firmware/components/fw_update/README.md](../firmware/components/fw_update/README.md):
  the firmware update library.
- [firmware/components/i2c_sim/README.md](../firmware/components/i2c_sim/README.md):
  simulated I2C sensors (native only).
- [firmware/components/imu_fusion/README.md](../firmware/components/imu_fusion/README.md):
  6-axis orientation filter.
- [firmware/components/link/README.md](../firmware/components/link/README.md):
  the device link.
- [firmware/components/mod_aux_link/README.md](../firmware/components/mod_aux_link/README.md):
  the aux link node and aux types.
- [firmware/components/mod_bus/README.md](../firmware/components/mod_bus/README.md):
  bus modules.
- [firmware/components/mod_imu_i2c/README.md](../firmware/components/mod_imu_i2c/README.md):
  the `imu.i2c` type.
- [firmware/components/mod_mock/README.md](../firmware/components/mod_mock/README.md):
  mock module types.
- [firmware/components/mod_motor/README.md](../firmware/components/mod_motor/README.md):
  motor module types.
- [firmware/components/mod_servo/README.md](../firmware/components/mod_servo/README.md):
  the servo type.
- [firmware/components/module_catalog/README.md](../firmware/components/module_catalog/README.md):
  the module types registered by the ESP32-S3 and STM32H723.
- [firmware/components/os_base/README.md](../firmware/components/os_base/README.md):
  the clock, mutex, event and task timer below `core_os`.
- [firmware/components/pid/README.md](../firmware/components/pid/README.md):
  PID math.
- [firmware/components/pin_drive/README.md](../firmware/components/pin_drive/README.md):
  the call that sets an output pin's drive, and its backends.
- [firmware/components/rtos_util/README.md](../firmware/components/rtos_util/README.md):
  tasks and synchronization.
- [firmware/components/velocity_estimator/README.md](../firmware/components/velocity_estimator/README.md):
  the velocity estimator.

### ESP-IDF platform and ESP32-S3 target

- [firmware/platforms/esp_idf/README.md](../firmware/platforms/esp_idf/README.md):
  the ESP-IDF layer: its components and the backends of `core`, `core_os`,
  `diag`, `os_base` and `rtos_util`.
- [firmware/targets/esp32s3/README.md](../firmware/targets/esp32s3/README.md):
  the ESP32-S3 target: images, partitions, startup sources.
- [bus_master_idf/README.md](../firmware/platforms/esp_idf/bus_master_idf/README.md):
  ESP-IDF master buses.
- [module_adapters_idf/README.md](../firmware/platforms/esp_idf/module_adapters_idf/README.md):
  ESP-IDF module adapters.
- [module_seams/README.md](../firmware/platforms/esp_idf/module_seams/README.md):
  module hardware seams.
- [motor_hal/README.md](../firmware/platforms/esp_idf/motor_hal/README.md):
  the MCPWM motor driver wrapper.
- [rotary_encoder_hal/README.md](../firmware/platforms/esp_idf/rotary_encoder_hal/README.md):
  the PCNT encoder counter.
- [servo_hal/README.md](../firmware/platforms/esp_idf/servo_hal/README.md):
  the LEDC servo output.
- [uart_comm/README.md](../firmware/platforms/esp_idf/uart_comm/README.md):
  the UART transport.

### STM32 platform and target

- [firmware/platforms/stm32/README.md](../firmware/platforms/stm32/README.md):
  the shared STM32 platform layer.
- [boot/README.md](../firmware/platforms/stm32/boot/README.md): the boot
  contract of the loaders and apps (handoff record, startup guard, checks).
- [bus_master/README.md](../firmware/platforms/stm32/bus_master/README.md):
  `bus_master` on STM32.
- [core_os/README.md](../firmware/platforms/stm32/core_os/README.md):
  STM32 core_os.
- [cortex_m/README.md](../firmware/platforms/stm32/cortex_m/README.md):
  shared Cortex-M helpers (quieting the core, jumping to a vector table).
- [cortex_m7/README.md](../firmware/platforms/stm32/cortex_m7/README.md):
  Cortex-M7 MPU, caches, fault record and retained SRAM4.
- [flash/README.md](../firmware/platforms/stm32/flash/README.md): H7
  and F4 internal flash.
- [gpio/README.md](../firmware/platforms/stm32/gpio/README.md): the GPIO
  helper.
- [i2c_v1_slave/README.md](../firmware/platforms/stm32/i2c_v1_slave/README.md):
  the interrupt-driven I2C v1 target.
- [i2c_v2/README.md](../firmware/platforms/stm32/i2c_v2/README.md): the
  I2C v2 master.
- [iwdg/README.md](../firmware/platforms/stm32/iwdg/README.md): the
  independent watchdog.
- [module_adapters/README.md](../firmware/platforms/stm32/module_adapters/README.md):
  STM32 module backends.
- [nor/README.md](../firmware/platforms/stm32/nor/README.md): external
  NOR.
- [octospi/README.md](../firmware/platforms/stm32/octospi/README.md):
  OCTOSPI indirect transport.
- [slave_buffers/README.md](../firmware/platforms/stm32/slave_buffers/README.md):
  buffer ownership shared by the SPI v1 and I2C v1 target drivers.
- [spi_h7/README.md](../firmware/platforms/stm32/spi_h7/README.md): the H7
  SPI master.
- [spi_v1_slave/README.md](../firmware/platforms/stm32/spi_v1_slave/README.md):
  the SPI v1 slave.
- [tim/README.md](../firmware/platforms/stm32/tim/README.md): the TIM
  driver.
- [usart/README.md](../firmware/platforms/stm32/usart/README.md): the
  USART driver.
- [usb/README.md](../firmware/platforms/stm32/usb/README.md): USB and CDC.
- [stm32_model/README.md](../firmware/test/native/tests/stm32_model/README.md):
  the register models of the native STM32 tests and their hardware rules.
- [firmware/targets/stm32h723/README.md](../firmware/targets/stm32h723/README.md):
  the STM32H723 target.

## Aux controller

- [aux_controller/bootloader/README.md](../aux_controller/bootloader/README.md):
  the F411 aux bootloader's pure part.
- [aux_controller/common/README.md](../aux_controller/common/README.md):
  the target-independent part.
- [aux_controller/runtime/README.md](../aux_controller/runtime/README.md):
  the target-shared runtime.
- [aux_controller/targets/esp32s3/README.md](../aux_controller/targets/esp32s3/README.md):
  the ESP32-S3 aux target.
- [aux_controller/targets/stm32f411/README.md](../aux_controller/targets/stm32f411/README.md):
  the F411 aux target.
- [aux_controller/test/support/README.md](../aux_controller/test/support/README.md):
  aux test support.

## Shared libraries

- [protocol/README.md](../protocol/README.md): the shared wire library.
- [hwcaps/README.md](../hwcaps/README.md): hardware capabilities and the
  resource checker.

## Host

- [host/README.md](../host/README.md): host builds and usage.
- [host/libdrivelink/README.md](../host/libdrivelink/README.md):
  libdrivelink.
- [host/cli/README.md](../host/cli/README.md): `drivelink-cli`.
- [host/agent/README.md](../host/agent/README.md): `drivelink-agent`.
- [host/config_yaml/README.md](../host/config_yaml/README.md):
  configuration files.
- [host/update/README.md](../host/update/README.md): the update library.
- [host/vdev/README.md](../host/vdev/README.md): the virtual device.
- [host/gui/README.md](../host/gui/README.md): the desktop GUI.
- [host/gui/design.md](../host/gui/design.md): the GUI design rules.
- [host/gui/design-figma.md](../host/gui/design-figma.md): the Figma guide
  for agents.
- [host/gui/installer/README.md](../host/gui/installer/README.md): the Windows
  installer, and what it does for updates.
- [host/gui/modules/imu.i2c/README.md](../host/gui/modules/imu.i2c/README.md):
  the `imu.i2c` panels, one per sensor model.
- [host/gui/resources/SOURCES.md](../host/gui/resources/SOURCES.md):
  bundled fonts and icons.
- [host/ros/drivelink_bringup/README.md](../host/ros/drivelink_bringup/README.md):
  the example bringup package.
- [host/ros/drivelink_hardware/README.md](../host/ros/drivelink_hardware/README.md):
  the ros2_control plugin.
- [host/test/README.md](../host/test/README.md): the host test programs and
  how each group runs.
- [host/test/bench/README.md](../host/test/bench/README.md): the bench
  library.
- [.vscode/extensions/drivelink-tests/README.md](../.vscode/extensions/drivelink-tests/README.md):
  the hardware tests in VS Code's Testing panel.
- [host/test/hil/README.md](../host/test/hil/README.md): the HIL pytest
  harness.

## HIL fixture

- [fixture/README.md](../fixture/README.md): the RP2350 HIL fixture.
- [fixture/docs/protocol.md](../fixture/docs/protocol.md): the fixture
  protocol.

## Tools and packaging

- [tools/dup/README.md](../tools/dup/README.md): the duplication gate.
- [tools/faults/README.md](../tools/faults/README.md): the fault catalog, planted
  faults that software tests must notice.
- [tools/feedback/README.md](../tools/feedback/README.md): reporting problems
  outside the task, and the GitHub REST module.
- [tools/gen/README.md](../tools/gen/README.md): the protocol generator.
- [tools/genlib/README.md](../tools/genlib/README.md): shared generator
  code.
- [tools/handbook/README.md](../tools/handbook/README.md): settings and
  platform generation and source ownership.
- [tools/hilrun/README.md](../tools/hilrun/README.md): the parts of the hardware
  test runner, `tools/hil.py`.
- [tools/hwcaps/README.md](../tools/hwcaps/README.md): the hardware
  capability generator.
- [tools/tests/repo/README.md](../tools/tests/repo/README.md): the tests of what
  the repository holds.
- [tools/validation/README.md](../tools/validation/README.md): the code
  behind `tools/validate.py`.
- [packaging/channels/README.md](../packaging/channels/README.md): the
  package record, the signed channel index, its keys, how a version is published and withdrawn, and the test vectors.
- [packaging/releases/README.md](../packaging/releases/README.md): the text for users of each release.
- [packaging/apt/README.md](../packaging/apt/README.md): the apt
  repository.
- [vendor/README.md](../vendor/README.md): vendored third-party sources.

## Skills

- [.claude/skills/](../.claude/skills/): the workflow skills (`/phase`,
  `/change`, `/initiative`, `/review-pr`, `/triage`, `/bench-run`, `/promote`,
  `/guide`, `drivelink-tooling`) and the code-health skills.
- [.agents/skills/](../.agents/skills/): stubs that send Codex and
  Antigravity to the `.claude/` copies.

## Plans

- [plans/hardware-checks/](../plans/hardware-checks/): one file per
  deferred hardware check, with its equipment and pass criteria.
- [plans/hardware-log.md](../plans/hardware-log.md): one row per hardware
  run.
- [plans/hil_automation/](../plans/hil_automation/): HIL automation.
- [plans/hw_tests/](../plans/hw_tests/): hardware tests: the same coverage on both
  mains, aux tests in the runner, ST-Link, VS Code panel; with the audit behind it.
- [plans/code_duplication/](../plans/code_duplication/): the `dup` check
  and reductions.
- [plans/imu_i2c/](../plans/imu_i2c/): MPU6050 and the `imu.i2c` type.
- [plans/agent_feedback/](../plans/agent_feedback/): how agents report problems
  outside their task, and triage.
- [plans/static_analysis/](../plans/static_analysis/): compiler warnings, stack
  frames, sanitizers, firmware layers, clang-tidy and lint.
- [plans/simulation/](../plans/simulation/): vdev and simulation in place of
  bench runs; an audit first.
- [plans/distribution/](../plans/distribution/): app updates, firmware
  install and recovery, release channels; with the audit behind it.
