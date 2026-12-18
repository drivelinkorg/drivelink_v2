# Aux firmware runtime

The target-shared part of the aux controller firmware that is not pure:
namespace `drivelink::aux_runtime`, CMake target `drivelink_aux_runtime` (on
`drivelink_aux_common`). Under ESP-IDF this directory is the `runtime`
component; elsewhere it is a plain CMake library of its pure parts for the
native tests (`../test/native/`, the `aux-native` check). A target supplies
the transport (its slave driver), the board and the platform adapters, and
wires the parts together in its `main`.

## What it holds

| Part | Header | Pure |
|---|---|---|
| `Transport`, `Wake`: the seam between the link task and a slave driver | [transport.hpp](include/drivelink/aux_runtime/transport.hpp) | no |
| `LinkRunner`: the link task | [link_runner.hpp](include/drivelink/aux_runtime/link_runner.hpp) | no |
| `RunnerSchedule`: its scheduling decisions | [schedule.hpp](include/drivelink/aux_runtime/schedule.hpp) | yes |
| `LinkSnapshot`, `NamedCounter` | [snapshot.hpp](include/drivelink/aux_runtime/snapshot.hpp) | yes |
| `StatsFormatter`: the console stats lines | [stats.hpp](include/drivelink/aux_runtime/stats.hpp) | yes |
| `SeamHal`, `BoardIo`: aux_common's `Hal` over the module hardware seams | [seam_hal.hpp](include/drivelink/aux_runtime/seam_hal.hpp) | yes |
| `StatsTask`: writes them every period | [stats_task.hpp](include/drivelink/aux_runtime/stats_task.hpp) | no |
| The adapter interfaces | [adapters.hpp](include/drivelink/aux_runtime/adapters.hpp), [port.hpp](include/drivelink/aux_runtime/port.hpp) | yes |
| The ESP-IDF adapters | [idf/](idf/include/drivelink/aux_runtime/idf_adapters.hpp) | no |

## One context

The link task is the one context that calls `LinkSlave`, its `Hal` and the
slave driver (the common README's "one context at a time"). It sleeps on a
task notification; the driver's interrupts (`Wake::fromIsr`), the periodic
poll timer and the one-shot control timer wake it. On each wake it services
the transport, runs `LinkSlave::poll()`, reprograms the control timer at the
next closed-loop deadline and feeds the task watchdog. Once a second it
copies LinkSlave's counters into a `LinkSnapshot` under its critical
section; the stats task reads only that snapshot and atomic counters, so
nothing on the link path formats or logs.

The real-time rules are the S3 target's: no heap, logging or blocking per
exchange or in interrupts (the `Hal`'s channel opens and closes at START are
the exception), interrupt code marked with `DRIVELINK_AUX_ISR`, tasks from
`rtos_util`.

## Adapters

One interface here, one implementation per platform; Phase 9c adds the
STM32 ones without touching the rest.

| Adapter | Interface | ESP-IDF |
|---|---|---|
| Wake timer, periodic and one-shot | `WakeTimer` | `IdfWakeTimer` (`rtos_util::TaskTimer`, an esp_timer) |
| Task watchdog | `TaskWatchdog` | `IdfTaskWatchdog` (`esp_task_wdt`) |
| Line sink for the stats | `LineSink` | `StdoutLineSink` |
| The runner's start-up errors | `RunnerLog` | `IdfRunnerLog` (`ESP_LOGE`/`ESP_LOGW` with the target's tag) |
| Critical section (task and interrupt) | `CriticalSection` in `port_impl.hpp` | a `portMUX_TYPE` spinlock |
| Interrupt-code attribute | `DRIVELINK_AUX_ISR` in `port_impl.hpp` | `IRAM_ATTR` |

The critical section and the interrupt attribute are compile-time (the
platform's `drivelink/aux_runtime/port_impl.hpp` on the include path), since
interrupt code must not take a virtual call. The task-context adapters are
virtual and outlive the parts that use them; none allocates per call.

## Seam Hal

`SeamHal` implements aux_common's `Hal` over the firmware's module hardware
seams (`mod_motor::hw::openPwmDir`, `openQuadrature`,
`mod_servo::hw::openServoPwm`): the S3 links their backends from
`module_adapters_idf`, STM32 (Phase 9c) its own. A target adds a `BoardIo`
for the driver enable, the straps, releasing a channel pin to its reset
state with a pull-down, and logging a refused open. Its open, close,
pin-release and write behaviour is the S3 aux's (D-11, a safety rule; the
header lists it): ask before changing any of it. It builds against the seam
headers only ([module_seams](../../firmware/platforms/esp_idf/module_seams/README.md)
under ESP-IDF).

## Wiring a target

1. Build the `Board`, the `Hal` (a `SeamHal` over the target's `BoardIo`) and
   `LinkSlave`, and call `LinkSlave::init()`.
2. Construct the driver (a `Transport`), the adapters, a `LinkRunner` with its
   `Config` (stack, priority, poll rate of 1 Hz to 1 MHz, optional core) and
   `start()` it; it refuses another poll rate.
3. Construct a `StatsTask` over the runner, the transport, the `Hal`'s error
   counters and a `LineSink`, and `start()` it if the target prints stats.

The stats lines' fields, order and spelling are a contract with
`host/test/aux_hil_bench.py` ([stats.hpp](include/drivelink/aux_runtime/stats.hpp)).

## Tests

`../test/native/` covers the pure parts: the stats lines against golden
text (`test_runtime_stats.cpp`), the schedule (`test_runtime_schedule.cpp`)
and the seam Hal against fake seams and a fake `BoardIo`
(`test_seam_hal.cpp`, fakes in `../test/support/`). The tasks run only on a
target and are checked on the bench.
