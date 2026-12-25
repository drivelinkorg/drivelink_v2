# STM32 core_os

The STM32 backends of [core_os](../../../components/core_os/README.md),
[os_base](../../../components/os_base/README.md) and
[rtos_util](../../../components/rtos_util/README.md), over their shared
FreeRTOS code. The adapter contracts are in those READMEs; this is what the
STM32 side adds.

## Source map

| Source | Implements | Backend of | Built by |
|---|---|---|---|
| [`clock.cpp`](src/clock.cpp) | `nowUs()` on TIM5 | os_base | H723, F411 |
| [`timer_service.cpp`](src/timer_service.cpp), [`task_timer.cpp`](src/task_timer.cpp) | Timer slots, the service task, `TaskTimer` | os_base | H723, F411 |
| [`task_platform.cpp`](src/task_platform.cpp) | Task creation | rtos_util | H723, F411 |
| [`memory.cpp`](src/memory.cpp) | `malloc` and `free` on the FreeRTOS heap | core_os | H723 app, F411 app |
| [`syscalls.cpp`](src/syscalls.cpp) | newlib stubs | core_os | Every STM32 executable |
| [`callback_timers.cpp`](src/callback_timers.cpp), [`periodic_task_stm32.cpp`](src/periodic_task_stm32.cpp) | `PeriodicTimer`, `OneShotTimer`, `PeriodicTask` | core_os | H723 app |
| [`watchdog.cpp`](src/watchdog.cpp) | Watchdog supervision | core_os | H723 app |
| [`kv_store_stm32.cpp`](src/kv_store_stm32.cpp) | littlefs KV on the external NOR, and the NOR's owner | core_os | H723 app |
| [`ota_stm32.cpp`](src/ota_stm32.cpp) | The OTA backend | core_os | H723 app |
| [`core_os_stm32.cpp`](src/core_os_stm32.cpp), [`crash_report.hpp`](include/stm32_core_os/crash_report.hpp) | Boot report, crash counter, capture ring, task and heap statistics | core_os | H723 app |

`src/family/<family>/core_os_family.hpp` holds the DWT unlock (H7 only) and
TIM5's RCC clock enable ([Families](../README.md#families)).

## Tasks and memory

- The task hook accepts core 0 and no affinity. Shared code gives stacks in
  bytes; the platform converts them to FreeRTOS words.
- The app's `malloc` and `free` use the FreeRTOS heap, so Link buffers and task
  stacks share one budget. On the H723 the heap is in AXI SRAM.
- H723 priorities, in
  [`priorities.hpp`](include/stm32_core_os/priorities.hpp)
  (multi_controller/D-119):

  | Task | Priority |
  |---|---|
  | Supervisor | 31 |
  | Timer service | 30 |
  | USB | 26 |
  | Link RX and TX | 25 |
  | Loops, their `priority` param one to one | 1..20 |
  | `core_cfg` | 4 |
  | diag | 3 |
  | main | 2 |

- `PeriodicTask` refuses a priority outside 1..20.

## Clock

- TIM5 gives a 1 MHz timebase and the deadline alarm, and uses no board pin.
  Its interrupt extends the 32-bit counter; readers include a pending wrap. The
  wrap must be serviced at least once per counter turn, about 72 minutes.
- `clockDiagnostics()` reports the wrap count and the longest overflow and
  alarm interrupt latency in microseconds.
- The DWT cycle counter stays enabled for fine measurements.

## Timers

- 32 slots serve periodic tasks and callback timers. The shortest period is
  500 µs.
- Task timers notify from TIM5's interrupt and count coalesced periods.
  Callback timers run on one service task, so keep callbacks short.
- An overdue burst can't keep TIM5 pending from its own interrupt: the handler
  then leaves at least 50 µs before the next compare, and keeps the queued
  absolute deadlines and elapsed counts.
- Timer state is guarded by the syscall-priority mask. The clock's short wrap
  and register snapshots use PRIMASK.
- Cancelling from outside the service task waits for a callback in flight, even
  one that has already cancelled itself. A self-cancelled timer can start again
  once its retiring callback exits.
- The deadline query returns the deadline of the last nonzero elapsed count the
  calling task took, or of the service callback that is running.

## Watchdog supervision

The watchdog task feeds the IWDG ([`iwdg/`](../iwdg/README.md)) every 100 ms
while every participant makes progress. The loader has already started the
IWDG.

- It also checks that TIM5 advances against the independent FreeRTOS tick; a
  stalled clock expires as `tim5_clock`.
- An expiry is terminal until the reset, also for a participant that
  unregistered after its deadline but before the next pass. The supervisor
  records the starved task's name for the next boot. When several participants
  expire together, the first registered is named.
- Startup health is published only through the supervisor
  (`commitStartupHealth()`), so only while supervision is healthy.
- A period change allows one watchdog transition interval per completed
  callback.
- A periodic task is a participant unless `setSupervised(false)` came first.
  `core_cfg` is not one, because SAVE and FACTORY_RESET erase NOR sectors for
  longer than a loop deadline.
- Repeated USB restarts count as progress for at most 500 ms, until the service
  has been stable for 100 ms.

## KV store

KV mounts [littlefs](../../../components/core_os/backend/littlefs/README.md) on
the board's OCTOSPI1 NOR partition. Flash calls belong on setup or
configuration paths.

- **Errors.** When a NOR operation fails, the KV call returns that failure as
  `stm32_nor::errorCode()`, `-(100 + 16 * operation + result)`, in place of
  littlefs's `LFS_ERR_IO`.
  - The operations are 0 probe, 1 read, 2 program, 3 erase and 4 verify; the
    result is the `stm32_nor::Result` value.
  - The codes lie below littlefs's own errors, map to the `io` category and
    reach the host as the `esp_err` of `core.NvsWriteFailed` and
    `core.NvsInitFailed`.
  - littlefs then refuses further I/O until the next remount, a reboot. Later
    calls return `LFS_ERR_IO` (-5) without touching the NOR.
- **Initialization budget.** After the flash probe, mount, the full blank scan
  and format share 3.5 s; the budget gates the start of each further operation.
  At 30 MHz the scan takes about 350 ms on the wire before command overhead,
  and Winbond's first metadata erases take up to 400 ms each. `main` has a 5 s
  supervision interval meanwhile.
- Only the first `kvInit()` of a boot may format. A storage error leaves USB
  and DFU recovery available.

## OTA

The app's backend over `fw_update::AppUpdate`
([fw_update](../../../components/fw_update/README.md)).

- **Store.** `withUpdateStore()` lends the NOR, under the KV mutex, as a
  `fw_update::Store` limited to the `staging` and `boot_state` regions. After a
  transport or verify failure it probes the NOR and repeats the operation once,
  as the loader's store does, so one late poll doesn't fail an upload.
- **Upload.** BEGIN and WRITE fill the staging slot, erasing 4 KiB sectors as
  writes advance. FINISH reads the bytes back and checks their SHA-256 and app
  descriptor. Select journals an install request that the loader carries out at
  the next reset. CONFIRM journals the running trial as confirmed.
- **STATUS** reports capacity 917,504, the logical running and boot slots from
  the journal's generation bit, and a pending confirmation.
- `otaImageUnconfirmed()` reads the journal and answers true when it can't.
- **NOR failures.** If the NOR has never answered a probe since boot, `info()`
  reports capacity 0, so ARM is not gated (multi_controller/D-121). Once it has
  answered, a NOR or journal failure returns `Io`, because the update state is
  then unknown.

## Boot report and statistics

The target calls `configure()` from `main()` before the scheduler starts, with:

- **The safe-mode crash counter:** three words and an ECC flush word in SRAM4
  after the handoff backup. It counts only with its magic and complement, so a
  power-on reads 0.
- **This boot's report** from the loader's handoff: the reset reason in the
  portable list, and the crash record, served only on the boot after the crash.
  A watchdog reset wins (named by the supervisor or not), then a fault record,
  then the software, power-on, brown-out and pin flags.
- **The version**, **the capture ring** (its own AXI SRAM region, outside the
  heap) and **the reboot path** through the loader.

Statistics:

- `GET_TASK_STATS` reports the eight fixed tasks by name (main, Link RX and TX,
  diag, the timer service, `core_cfg`, USB and the supervisor) and the FreeRTOS
  heap's free, minimum and largest block (multi_controller/D-123).
- The idle task's run-time counter, on TIM5's microseconds, gives the CPU load
  in STATUS.
- The app's runtime statistics keep the stack high-water marks of main, the
  watchdog, the timer service, Link, USB and idle.
- The diag sink forwards to the shared diag backend.

## Tests

Native, in `firmware/test/native/tests/`: `test_stm32_timer_service.cpp` (the
service on a FreeRTOS shim), `test_stm32_timing.cpp` (clock samples, timer
queue, supervisor) and `test_stm32_diagnostics.cpp` (boot report). The rest
builds in `fw-h723` and `aux-f411` and runs on the
[bench](../../../../docs/bench.md).
