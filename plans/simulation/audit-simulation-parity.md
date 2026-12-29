# Simulation parity matrix

Part of [SIM1b](phase-sim1b.md); the method, the measurements and the findings (`SF-nn`) are in
[audit-simulation.md](audit-simulation.md). Pinned to `main` at `b1fb0781`.

**Short answer.** The portable code (core, modules, protocol, aux common) runs unchanged in the native
tests and mostly in vdev. Below it the picture splits: many STM32 drivers run natively on small
register models, no ESP-IDF platform source runs anywhere, and neither do the FreeRTOS backends,
the targets' own sources or the aux link task.

## How to read it

| Mark | Meaning |
|---|---|
| **P** | The production source is compiled and run |
| **P/F**, **P/M**, **P/R** | Production source over a fake (records calls, returns what the test sets), over a model (behaves like the part), or over a register model |
| **M**, **F** | Only a model or a fake stands in for it |
| **H** | Only its headers or arithmetic run; the source that touches hardware does not |
| **–** | Nothing stands in for it |

*Native* means the firmware's and the aux controller's native tests. *vdev* means `drivelink-vdev`
under the host, GUI, agent, ROS and HIL tests. Whether a source is compiled is **verified** from the
compile commands of the three builds ([compile map](audit-simulation.md#compile-map)). What a mark
hides is **inferred** from the source, unless a probe (`PR-n`, [fault
probes](audit-simulation.md#fault-probes)) is named. Sources are `.cpp` files. Every driver is also compiled for its target in
CI, where the STM32 unit tables are checked against the CMSIS names with `static_assert`.

## Module types

All types of the [platform reference](../../docs/platforms.md).

| Type | Native | vdev | Hidden without a board | Rests on |
|---|---|---|---|---|
| `actuator.mock` | P | P | Nothing of its own | [mod_mock](../../firmware/components/mod_mock/README.md), `test_core_*` |
| `feedback.mock` | P | P | Nothing of its own | as above |
| `fusion.mock` | P | P | Nothing of its own | as above |
| `controller.cascade_pid` | P | P | Execution time on the MCU | `mod_motor/src/controller.cpp`, `test_motor_modules` |
| `actuator.pwm_dir` | P/F | **–**, not registered | Everything below `mod_motor::hw`: PWM, direction pin, forced level, pin state at reset | `fake_motor_hw`, [motor_hw_sim.cpp](../../host/vdev/src/motor_hw_sim.cpp), SF-03 |
| `feedback.quadrature` | P/F | **–**, not registered | Counter, filter, wrap, pull-ups | as above |
| `actuator.servo_pwm` | P/F | P/M | The timer. The model follows the S3's LEDC pool, also with the H723 profile | `fake_servo_hw`, [servo_hw_sim.cpp](../../host/vdev/src/servo_hw_sim.cpp), SF-04 |
| `imu.i2c` | P/M | P/M | Electrical faults, real transfer time, sensor behavior outside the datasheet | [i2c_sim](../../firmware/components/i2c_sim/README.md), PR-6, PR-7 |
| `bus.i2c` | P/F | P/M | Transfer time (a transfer returns at once), clock stretching, target-specific error codes | `fake_bus_master`, [i2c_master_sim.cpp](../../host/vdev/src/i2c_master_sim.cpp), SF-04 |
| `bus.spi` | P/F | **–**, not registered | DMA, chip select timing, clock, buffer placement | `test_hardware_bus`, SF-03 |
| `bus.sim` | P | P | It is the model; no board has it | [bus_sim.cpp](../../firmware/components/mod_bus/src/sim/bus_sim.cpp) |
| `link.aux` | P | P over `bus.sim` | Exchanges that are still pending or late: `bus.sim` ends each one at once. Native covers them with `aux_bus_adapter.hpp` | `mod_aux_link/src/engine.cpp:499`, SF-05 |
| `actuator.aux_pwm_dir` | P | P | The aux's timer and pins | `test_aux_types_module`, `aux_smoke.py` |
| `feedback.aux_quadrature` | P | P | The aux's counter | as above |
| `actuator.aux_servo_pwm` | P | P | The aux's servo timer | as above |
| `controller.aux_cascade_pid` | P | P | Control timer jitter on the aux; the plant is a first-order model | as above, [motor_plant.cpp](../../host/vdev/src/motor_plant.cpp) (then `aux_plant.cpp`) |

## Core services

| Service | Native | vdev | Hidden without a board | Rests on |
|---|---|---|---|---|
| Registry, descriptors, layout, wiring order | P | P | Nothing of its own | `core/src/registry.cpp`, `layout_validation.cpp`, `pending_layout.cpp` |
| Parameters and staging | P | P | Two cores, cache and priority effects | `param_service.cpp`, `test_core_threaded` |
| Command groups, subscriptions, sources | P | P | as above | `group_service.cpp`, `source_service.cpp` |
| Loops and their timing | P, also stepped by hand | P on PC threads | Timer interrupts, preemption, real overruns, stack use | `loop.cpp`, `core_os_native.cpp`, SF-06 |
| Arm, disarm, watchdog, stall monitor | P | P | The timer interrupt that runs the monitor and the hardware's forced level | `safety.cpp`, `test_core_safety` |
| Capture | P | P | Internal RAM and PSRAM, copy cost | `capture_service.cpp` |
| Test generator | P | P at 50 Hz | Jitter at real loop rates | `testgen_service.cpp`, SF-09 |
| Command service (dispatch) | P | P | Nothing of its own | `command_*.cpp` |
| Command link `CoreLink`: queue, refusals, status, events | P, 1 case | **M**: vdev has its own | Queue-full refusals, retries, status assembly, the refusal of an ARM that a DISARM overtook | `core_link.cpp`, `host/vdev/src/main.cpp`, SF-01, PR-4, PR-5 |
| Byte link (`link`) | P/F | **M**: vdev has its own | Task priorities, stack, UART and USB timing | `link/src/link.cpp`, `test_firmware_link`, SF-01 |
| Link settings and trial | P | P | A baud rate that the wire doesn't carry | `link_settings.cpp`, `link_service.cpp`; PTY tests on Linux |
| Persistence of parameters and layout | P | P | The store below it, see KV | `persistence.cpp`, `config_blob.cpp` |
| Diagnostics table and codecs | P | P | Nothing of its own | `diag/src/` |
| Diagnostics reporter and sink | **–** | **M**: vdev has its own | The whole reporter: latched, record and counter messages, flags, retry | `diag/backend/freertos/src/` (699 lines), SF-01 |
| Time responder | P | **M**: vdev has its own on the shared codecs | The device's responder, timestamp latency | `link.cpp:769`, `host/vdev/src/main.cpp:422`, SF-01 |
| OTA service | P/M | P/M | Image execution, flash, boot selection. Boot and update: D-3 | `ota_service.cpp`, `ota_native.cpp` |
| Update engine and journal (`fw_update`) | P/M | P in the aux model | Real flash timing and power loss. Boot and update: D-3 | `fw_update/src/`, `test_fw_update` |
| Aux update service | P | P | The wire below | `aux_update_service.cpp`, `aux_update_smoke.py` |
| Safe mode and crash counter | P/M | P/M | Reset reasons, retained RAM | `boot.cpp`, `kv_store_native.cpp` |
| Crash record | H | **–** | Panic capture and decoding on the MCU | `test_stm32_diagnostics` |
| Task statistics | P/F | partly: loops, no stack marks | Stack marks and heap | `command_system.cpp`, `core_os_native.cpp:225` (returns nothing) |
| Pin checks, allocation, drive levels | P | P for the board's profile | Whether the pin really is free, and the applied register | `hwcaps`, `pin_drive.cpp`, `pin_drive_sim.cpp` |
| RAM estimate | P | P | The real heap: the estimate has no check against it here | `ram_estimate.cpp` |
| Module catalog | P | own list | A type missing from a target's list | `module_catalog`, `host/vdev/src/main.cpp` |

## Operating-system services

| Service | Native | vdev | Hidden without a board | Rests on |
|---|---|---|---|---|
| Clock | M | M (`steady_clock`) | Wrap, drift, read cost | `os_base/backend/native` |
| Periodic tasks and timers | M | M | Tick of 10 ms, priorities, core affinity, watchdog registration | `core_os_native.cpp`, SF-06 |
| Mutexes and events | M | M | Priority inheritance, calls from interrupts | `sync_native.cpp` |
| Queues and notifications | M | – | as above | `rtos_native.cpp` (1 ms tick), not in vdev |
| Stoppable task | M | – | Join order and deletion under FreeRTOS | `rtos_util/backend/freertos/src/stoppable_task.cpp` (145 lines) not compiled |
| Rule against allocation and blocking in real-time code | P, only here | P, only here | Nothing: the native backend checks it, the device build doesn't | `realtime_native.cpp`, `realtime_noop.cpp` |
| Key-value store | M in memory or files | M in files | NVS and NOR behavior, write time, wear | `kv_store_native.cpp` |
| littlefs store (H723) | P/M | – | The NOR below; power cuts are modelled | `lfs_kv.cpp`, `test_lfs_kv` |
| Watchdog | M, does nothing | M, does nothing | Every hardware reset by a watchdog | `core_os_native.cpp` |
| Memory: heap, PSRAM, stack | – | reported from options | All of it | SF-06 |

## ESP-IDF platform folders

None of the 27 sources (2,652 lines) is compiled by a software test (SF-02). *Stand-in* is what runs
in their place.

| Folder | Sources, lines | Native | vdev | Stand-in | Hidden without a board |
|---|---|---|---|---|---|
| `bus_master_idf` | 3, 484 | – | – | `fake_bus_master`; `i2c_master_sim` | I2C and SPI driver use, aborts, line clearing, `Boot0` |
| `core` | 2, 68 | – | – | vdev's own configuration | Kconfig values, CPU load, bench crash |
| `core_os` | 7, 778 | – | – | native backend | NVS, OTA API, crash capture, task watchdog, timers |
| `diag` | 1, 26 | – | – | – | The reporter's hooks |
| `module_adapters_idf` | 4, 160 | – | – | fakes; vdev's models | Mapping of seam calls and errors to the drivers |
| `module_seams` | none: a build file for the seams' headers | – | – | – | Nothing: the headers are in the shared components, which both builds use |
| `motor_hal` | 2, 308 | – | – | `fake_motor_hw` | MCPWM operators, forced level, pool of units |
| `os_base` | 2, 173 | – | – | native backend | `esp_timer` fences, `TaskTimer` |
| `rotary_encoder_hal` | 2, 238 | – | – | `fake_motor_hw` | PCNT limits, filter, accumulation |
| `rtos_util` | 1, 34 | – | – | `rtos_native.cpp` | Core pinning |
| `servo_hal` | 2, 260 | – | – | `fake_servo_hw`; `servo_hw_sim` | LEDC pool. vdev holds a copy of its rules (SF-04) |
| `uart_comm` | 1, 123 | – | – | in-memory transports | UART events, overruns, baud change |

## STM32 platform folders

| Folder | Native | vdev | Not compiled in a software test | Hidden without a board |
|---|---|---|---|---|
| `boot` | P | – | – | Retained RAM, real vectors. Boot: D-3 |
| `bus_master` | – | – | `gpio`, `i2c`, `spi` (439 lines) | Pin and unit claims, DMA buffer pool, line clearing |
| `cmake` | no source | – | – | Checked by the target builds |
| `config` | no source | – | – | Checked by the target builds |
| `core_os` | P for `timer_service.cpp`; H for the timer queue, the watchdog supervisor and the crash report | – | 12 of 13 sources (1,128 lines) | KV and OTA glue, watchdog, task platform, clock |
| `cortex_m` | – | – | both (137 lines) | Vector jump, fault trampolines. Boot: D-3 |
| `cortex_m7` | – | – | all four (204 lines) | MPU, caches, retention, ROM jump |
| `flash` | H (geometry) | – | `f4_flash`, `internal_flash` (454 lines) | Program and erase sequences. Update: D-3 |
| `gpio` | P/R | – | – | Electrical behavior |
| `i2c_v1_slave` | P/R | – | `units_f411` | Clock stretching, interrupt latency |
| `i2c_v2` | P/R | – | `i2c_units_h72x`, `notify_freertos` | Timing rules, for example the wait with PE cleared (PR-2) |
| `iwdg` | H (arithmetic) | – | `iwdg` (49 lines) | The reset itself |
| `module_adapters` | P/R for pins and drive | – | `motor_hw`, `servo_hw`, `reset_line` (218 lines) | Seam mapping, shared timers |
| `nor` | P/M | – | – | Real flash timing |
| `octospi` | – | – | `indirect` (142 lines) | The whole NOR transport |
| `slave_buffers` | P | – | – | Interrupt races |
| `spi_h7` | P/R | – | `os_stm32`, `spi_units_h72x` | Order rules of the registers (PR-1), DMA and cache |
| `spi_v1_slave` | P/R | – | `units_f411` | NSS edge timing |
| `tim` | P/R | – | `tim_units_h72x` | Input settling (PR-3), waveforms |
| `usart` | P/R | – | `usart_units_h72x` | Line timing, FIFO behavior beyond the model |
| `usb` | P for `usb_lifecycle.cpp` | – | `usb_cdc`, `usb_descriptors` (647 lines) | Enumeration, endpoints, the transport's task |

## Shared FreeRTOS backends

| Source | Lines | Native | vdev | Hidden without a board |
|---|---|---|---|---|
| `core/backend/freertos/src/core_link.cpp` | 217 | P | M | See *Command link* above |
| `diag/backend/freertos/src/` (3 files) | 699 | – | M | The reporter |
| `core_os/backend/freertos/src/periodic_task_freertos.cpp` | 33 | – | – | Periodic task start and stop |
| `os_base/backend/freertos/src/` (2 files) | 69 | – | – | Mutex and event wrappers |
| `rtos_util/backend/freertos/src/` (2 files) | 188 | – | – | `StoppableTask`, queues |
| `bus_master/backend/freertos/src/sleep_freertos.cpp` | 20 | – | – | Tick rounding of sensor waits |

## Aux controller functions

| Function | Native | vdev | Hidden without a board | Rests on |
|---|---|---|---|---|
| Link slave: frames, sessions, mailbox | P | P | Reply prepared too late for the next exchange | `link_slave.cpp`, `program_handler.cpp`, `test_link_slave` |
| Configure check, board description | P | P for the simulated board | Pins of the real board | `configure_check.cpp`, `board.cpp`, `test_board` |
| Channel bank: PWM, encoder, servo | P/F | P/M | The seams' backends | `channel_bank.cpp`; vdev uses its own `SimHal`, not `SeamHal` (SF-04) |
| Closed loop | P/F | P/M | Control timer jitter | `closed_loop.cpp`, `test_control_timer` |
| Aux watchdog and arm generation | P | P | The link task that polls it | `watchdog.cpp`, `test_watchdog` |
| Driver enable and pin fallback at reset | P/F | M | The board IO and the pins themselves | `seam_hal.cpp`, `test_seam_hal` |
| Identity and versions | P | M: vdev's version | The image's descriptor | `test_identity` |
| Pin drive over the link | P | P/M | The register | `test_aux_link_module` |
| Bootloader and update over the link (F411) | P/M | P/M over a RAM flash | Flash, vector jump. Boot and update: D-3 | `aux_controller/bootloader`, `sim_aux_program.cpp` |
| ROM recovery through BOOT0 and NRST | P/M | P/M | The ROM's real timing | `rom_driver.cpp`, `sim_stm32_rom.cpp` |
| SPI slave transport | F411: P/R; S3: – | – | S3 slave driver use (195 lines), the F411's `spi_transport.cpp` (85) | `test_stm32_f4_spi_slave`; `spi_slave.cpp` |
| I2C slave transport | F411: P/R; S3: – | – | S3 slave driver use (355 lines), the F411's `i2c_transport.cpp` (88), stretching | `test_stm32_f4_i2c_slave`; `i2c_slave.cpp` |
| Target start, boards, clocks, console | H | – | All target sources: S3 817 lines, F411 1,556 lines | `test_s3_target`, `test_f411_target` |

## `aux_controller/runtime/`

| Part | Native | vdev | Hidden without a board |
|---|---|---|---|
| `schedule.hpp`: scheduling decisions | P | – | Nothing of its own |
| `watchdog_handover.hpp` | P | – | Nothing of its own |
| `snapshot.hpp`, `stats_format.cpp` | P | – | Nothing of its own |
| `seam_hal.cpp` | P/F | – | The seams' backends |
| `adapters.hpp`: interfaces | H | – | Nothing of its own |
| `transport.hpp`, `port.hpp`: interfaces that need the platform's headers | – | – | Critical sections, wake-ups from interrupts |
| `link_runner.cpp`: the link task (126 lines) | – | – | Wake-ups, order of service, poll and timer, watchdog feed (SF-05) |
| `stats_task.cpp` (35 lines) | – | – | The console task |
| `idf/`: ESP-IDF adapters (42 lines) | – | – | Timers, task watchdog |
| `stm32/`: STM32 adapters (206 lines) | – | – | Timers, watchdog handover, console, error log |

## Target sources

Beyond the rows that the phase asks for, because they are part of what only a board runs.

| Target | Sources, lines | Native | vdev |
|---|---|---|---|
| `firmware/targets/esp32s3/main` | 2, 156 | – | – |
| `firmware/targets/stm32h723/app`, `src` | 12, 2,047 | H (memory map, clock plan) | – |
| `firmware/targets/stm32h723/bootloader` | 3, 486 | – (its engine: P) | – |
