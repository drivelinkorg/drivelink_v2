# Aux firmware runtime

The target-shared part of the aux controller firmware that is not pure: namespace
`drivelink::aux_runtime`, CMake target `drivelink_aux_runtime` (on
`drivelink_aux_common`). A target supplies the transport (its slave driver), the
board and the platform adapters, and wires the parts together in its `main`.

| Build | Gets |
|---|---|
| ESP-IDF | This directory is the `runtime` component |
| An STM32 target that sets `DRIVELINK_AUX_RUNTIME_PLATFORM=stm32` before adding it | Also `drivelink_aux_runtime_stm32`: the tasks and the STM32 adapters, on the target's FreeRTOS, `rtos_util`, `core_os` and the IWDG helper |
| Elsewhere | A plain CMake library of its pure parts, for the native tests |

## Source map

| Part | Header | Pure |
|---|---|---|
| `Transport`, `Wake`: the seam between the link task and a slave driver | [transport.hpp](include/drivelink/aux_runtime/transport.hpp) | no |
| `LinkRunner`: the link task | [link_runner.hpp](include/drivelink/aux_runtime/link_runner.hpp) | no |
| `RunnerSchedule`: its scheduling decisions | [schedule.hpp](include/drivelink/aux_runtime/schedule.hpp) | yes |
| `LinkSnapshot`, `NamedCounter` | [snapshot.hpp](include/drivelink/aux_runtime/snapshot.hpp) | yes |
| `StatsFormatter`: the console stats lines | [stats.hpp](include/drivelink/aux_runtime/stats.hpp) | yes |
| `StatsTask`: writes them every period | [stats_task.hpp](include/drivelink/aux_runtime/stats_task.hpp) | no |
| `SeamHal`, `BoardIo`: aux_common's `Hal` over the module hardware seams | [seam_hal.hpp](include/drivelink/aux_runtime/seam_hal.hpp) | yes |
| The adapter interfaces | [adapters.hpp](include/drivelink/aux_runtime/adapters.hpp), [port.hpp](include/drivelink/aux_runtime/port.hpp) | yes |
| `WatchdogHandover`: who feeds a single hardware watchdog | [watchdog_handover.hpp](include/drivelink/aux_runtime/watchdog_handover.hpp) | yes |
| The ESP-IDF adapters | [idf/](idf/include/drivelink/aux_runtime/idf_adapters.hpp) | no |
| The STM32 adapters | [stm32/](stm32/include/drivelink/aux_runtime/stm32_adapters.hpp) | no |

## One context

The link task is the one context that calls `LinkSlave`, its `Hal` and the slave
driver (the common README's "one context at a time").

- It sleeps on a task notification. The driver's interrupts (`Wake::fromIsr`),
  the periodic poll timer and the one-shot control timer wake it.
- On each wake it services the transport, runs `LinkSlave::poll()`, reprograms the
  control timer at the next closed-loop deadline and feeds the task watchdog.
- Once a second it copies LinkSlave's counters into a `LinkSnapshot` under its
  critical section. The stats task reads only that snapshot and atomic counters,
  so nothing on the link path formats or logs.

**Real-time rules:** no heap, logging or blocking per exchange or in interrupts
(the `Hal`'s channel opens and closes at START are the exception), interrupt code
marked with `DRIVELINK_AUX_ISR`, tasks from `rtos_util`.

## Adapters

One interface here, one implementation per platform.

| Adapter | Interface | ESP-IDF | STM32 |
|---|---|---|---|
| Wake timer, periodic and one-shot | `WakeTimer` | `IdfWakeTimer` (`rtos_util::TaskTimer`, an esp_timer) | `Stm32WakeTimer` (`rtos_util::TaskTimer`, a TIM5 timer-service slot; one-shot to 1 µs, periodic from 500 µs) |
| Task watchdog | `TaskWatchdog` | `IdfTaskWatchdog` (`esp_task_wdt`) | `IwdgTaskWatchdog` (the IWDG, handed over: the link task feeds it from `add()` to `remove()`, the console task before and after) |
| Line sink for the stats | `LineSink` | `StdoutLineSink` | `CdcLineSink` (the USB CDC console, one whole line at a time under one lock shared with the console task; a line that can't go at once is dropped and counted) |
| The runner's start-up errors | `RunnerLog` | `IdfRunnerLog` (`ESP_LOGE`/`ESP_LOGW` with the target's tag) | `Stm32RunnerLog` (`aux error:` / `aux warning:` lines, kept and written again on each USB connection) |
| Critical section (task and interrupt) | `CriticalSection` in `port_impl.hpp` | a `portMUX_TYPE` spinlock | `taskENTER_CRITICAL()` and `taskENTER_CRITICAL_FROM_ISR()`, the saved mask kept for the exit |
| Interrupt-code attribute | `DRIVELINK_AUX_ISR` in `port_impl.hpp` | `IRAM_ATTR` | empty (flash code runs in interrupts) |

- **Compile-time:** the critical section and the interrupt attribute (the
  platform's `drivelink/aux_runtime/port_impl.hpp` on the include path), since
  interrupt code must not take a virtual call.
- **Virtual:** the task-context adapters. They outlive the parts that use them,
  and none allocates per call.
- **STM32 timer binding:** the STM32 `TaskTimer` binds its task's handle when it is
  created, and `LinkRunner::start()` creates and starts the poll timer before the
  link task exists. `Stm32WakeTimer` records that start, and the target calls
  `startDeferred()` once `start()` returned (until then the link task's 10 ms
  sleep bound wakes it). The control timer binds on its first call from the
  running task.

## Seam Hal

`SeamHal` implements aux_common's `Hal` over the firmware's module hardware seams
(`mod_motor::hw::openPwmDir`, `openQuadrature`, `mod_servo::hw::openServoPwm`).

- The S3 links their backends from `module_adapters_idf`, STM32 from
  [`module_adapters`](../../firmware/platforms/stm32/module_adapters/README.md).
- A target adds a `BoardIo` for the driver enable, the straps, releasing a channel
  pin to its reset state with a pull-down, and logging a refused open.
- Its open, close, pin-release and write behaviour is a safety rule
  (aux_controller/D-11; the header lists it): ask before changing any of it.
- Drive levels go through [`pin_drive::set()`](../../firmware/components/pin_drive/README.md):
  a motor's after its open, which forces PWM low, and before `releaseForce()`.
- It builds against the seam headers only
  ([module_seams](../../firmware/platforms/esp_idf/module_seams/README.md) under
  ESP-IDF).

## Wiring a target

1. Build the `Board`, the `Hal` (a `SeamHal` over the target's `BoardIo`) and
   `LinkSlave`, and call `LinkSlave::init()`. A target with a bootloader (the
   F411) passes `LinkSlave` an `AppProgramHandler` over its own `BootloaderEntry`
   ([program hook](../common/README.md#program-hook-program_handlerhpp)); the
   runtime itself has no part in it.
2. Construct the driver (a `Transport`), the adapters, a `LinkRunner` with its
   `Config` (stack, priority, poll rate of 1 Hz to 1 MHz, optional core) and
   `start()` it; it refuses another poll rate.
3. Construct a `StatsTask` over the runner, the transport, the `Hal`'s error
   counters and a `LineSink`, and `start()` it if the target prints stats.

The stats lines' fields, order and spelling are a contract with
`host/test/aux_hil_bench.py`
([stats.hpp](include/drivelink/aux_runtime/stats.hpp)).

## Tests

[`../test/native/`](../test/native/) (the `aux-native` check) covers the pure
parts:

- `test_runtime_stats.cpp`: the stats lines against golden text;
- `test_runtime_schedule.cpp`: the schedule;
- `test_runtime_handover.cpp`: the watchdog hand-over;
- `test_seam_hal.cpp`: the seam Hal against fake seams and a fake `BoardIo` (fakes
  in [`../test/support/`](../test/support/README.md)).

The tasks run only on a target and are checked on the bench.
