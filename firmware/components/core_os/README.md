# core_os

The OS and platform interface of the firmware core and the virtual device:
the same [public headers](include/core_os/) over backends chosen at build
time. Callers supply task settings and resource limits.

| Backend | Supplies | Selected by |
|---|---|---|
| [Shared FreeRTOS](backend/freertos/) | Tasks, mutexes, events and fixed queues | Both main controllers |
| [ESP-IDF](../../platforms/esp_idf/README.md#core_os) | Clock, timers, watchdog, storage, memory, OTA; its task hook maps affinity | The [IDF component](CMakeLists.txt) |
| [STM32](../../platforms/stm32/core_os/README.md) | The same on the H723 | The H723 application |
| [Native](backend/native/) | All of it on desktop threads and files | The [native build](../../test/native/CMakeLists.txt) and vdev |

## Scheduling and callback lifetime

The owner serializes task and timer lifecycle calls.

| Adapter | ESP-IDF | Native |
|---|---|---|
| [PeriodicTask](include/core_os/periodic_task.hpp) | A timer wakes a dedicated task. Notification counts include missed periods. Real-time tasks register with the Task WDT before the timer starts, feed it after callbacks, and unregister on stop. Stop fences the timer before joining the task. | A worker waits on deadlines and passes the elapsed period count. Stop and period changes wake it. Affinity is observable by tests but does not constrain the desktop scheduler. |
| [PeriodicTimer](include/core_os/periodic_timer.hpp) | The callback runs on the ESP timer task, independently of loop progress. Stop fences callbacks before releasing their context. | A separate thread runs callbacks under the real-time guard. Stop joins the worker. |
| [OneShotTimer](include/core_os/one_shot.hpp) | Cancellation stops a pending timer. A callback already running can outlive cancellation. Its context must stay valid until it finishes. | Cancellation wakes and joins the worker, including a callback already in progress. |
| [Event](include/core_os/event.hpp) and [clock](include/core_os/clock.hpp) | A static binary semaphore coalesces signals. A positive timeout rounds up to ticks with an extra tick for the minimum delay. Time comes from the monotonic ESP timer. | A flag and condition variable coalesce signals. Signalling briefly acquires the event mutex. Time comes from a steady clock. |

- **Native:** every timed wait above goes through
  [TimedWait](backend/native/include/core_os/detail/timed_wait.hpp). On Windows
  it uses a high-resolution waitable timer, because MinGW ends a timed condition
  variable wait on a 15.6 ms step whatever timer resolution the process requests
  (ci_gate/D-19). There the PeriodicTask and PeriodicTimer threads also run at
  time-critical priority, so other programs don't take their CPU time
  (ci_gate/D-21).
- **STM32H723:** TIM5 wakes periodic tasks and the callback service.
  Cancelling either callback timer fences the callback from other tasks. The
  watchdog and timer ownership rules are in the
  [STM32 backend README](../../platforms/stm32/core_os/README.md).
- **Affinity on the ESP32-S3:** a task started with no affinity can become
  pinned after using the FPU. In instrumented (`CONFIG_CORE_BENCH_CRASH`)
  builds, `PeriodicTask::placement()` exposes initial and post-callback
  placement through `GetTaskStats`. Read observations outside the real-time
  path. The fixed tasks' rows give the core each is pinned to in every build.

### Shared by the backends (code_duplication/D-47)

- `PeriodicTask`'s constructor, destructor and accessors
  ([periodic_task_freertos.cpp](backend/freertos/src/periodic_task_freertos.cpp)).
  Each backend keeps its own `start()`, `setPeriod()`, `stop()` and tick
  loop: the ESP-IDF Task WDT and bench-crash placement, the STM32 watchdog
  supervisor and timer service.
- The argument checks of every backend, native included
  ([periodic_checks.hpp](include/core_os/detail/periodic_checks.hpp)): a
  running task, a null body and a period under the backend's minimum are
  refused; each backend returns its own error value.
- The fixed-task stack rows
  ([fixed_tasks.hpp](backend/freertos/include/core_os/detail/fixed_tasks.hpp),
  filled by the pure
  [fixed_task_rows.hpp](include/core_os/detail/fixed_task_rows.hpp)): the
  free stack is in bytes on both (`StackType_t` is one byte on ESP-IDF).
- The diag sink's forwarding to the diag component
  ([diag_sink_freertos.cpp](backend/freertos/src/diag_sink_freertos.cpp)).

The task and timer owners derive from `NonCopyable`
([types.hpp](include/core_os/types.hpp)). A module hardware seam hands out
its device through [`openOrNull()`](include/core_os/hardware_open.hpp): the
adapter's setup returns its error, and a failed object is destroyed,
releasing what it claimed.

## Tick-safe operations and instrumentation

The allocation and blocking constraints are the
[firmware real-time rules](../../CLAUDE.md#real-time-and-lifecycle-constraints).

- **Allowed in a loop tick:** reading the clock, signalling an event, one
  attempt at a [mutex](include/core_os/mutex.hpp), incrementing diagnostic
  counters, raising or clearing **latched** conditions, and querying active
  safety flags.
- **On a task outside the tick:** reporting a record and clearing a
  **record** condition.
- The [diagnostic sink](include/core_os/diag_sink.hpp) accepts explicit
  instance identity and takes the live diagnostic timing settings. Install
  the single-device disarm observer before enabling loops. Clear it after
  stopping them so the configuration caller fences in-flight notifications
  before releasing the callback context.
- Use the [atomic capability check](include/core_os/atomics.hpp) for shared
  words. It accounts for IDF's out-of-line word atomics on PSRAM builds. Keep
  shared atomic storage in internal RAM.

[RealtimeScope](include/core_os/realtime.hpp) instruments native execution;
on the targets the guard is a no-op.

- It counts C++ allocation, project C allocator calls routed through linker
  wrappers, blocking mutex acquisition, event waits and KV operations. The
  wrappers use `--wrap`; on Windows they look up the C runtime's functions at
  run time, since lld's MinGW `--wrap` also redirects the import pointer.
- Native tests can install a
  [violation sink](backend/native/include/core_os/native_realtime.hpp).
- Vdev installs
  [bounded diagnostic sinks](backend/native/include/core_os/native_diag.hpp)
  before starting tasks and detaches them after joining.
- Native counters use fixed atomic storage, and the recording sink the native
  tests use preallocates 4096 reports (kept across `resetRecordedDiag()`), so
  a record from a real-time tick does not allocate.

## Storage, reset and image state

**[KvStore](include/core_os/kv_store.hpp)**
- ESP-IDF opens NVS handles per call and commits each write or erase. A
  missing read leaves the namespace absent. Enumeration collects namespaces
  before invoking the caller. On exhausted pages or an incompatible NVS
  version, `kvInit()` erases the partition, retries, and reports the erase.
- STM32H723: `kvInit()` mounts [littlefs](backend/littlefs/README.md) in the
  NOR's KV region and formats only verified blank media.
- Native is in-memory by default. Attaching an
  [exclusive file store](backend/native/include/core_os/native_file.hpp)
  before boot makes each blob durable by flushing and atomically replacing
  it. `setDurableWrites(false)` (vdev's test setting) keeps the atomic
  replace and skips the flushes for every native file write: KV blobs, the
  boot state and OTA metadata.
- A multi-blob save relies on the core's generation commit.

**[Boot information](include/core_os/boot_info.hpp)**
- ESP-IDF: panic and interrupt/task watchdog resets count as crashes. RTC
  no-init words retain the count across resets and validate it with a magic
  value and complement.
- Native: process state survives Core reconstruction. An attached boot file
  carries reset state across vdev processes.
- `firmwareVersion()` is the app description's `MAJOR.MINOR.PATCH`, a suffix
  ignored: an aux link node checks the aux's HELLO against it. Native has a
  settable fake (`native::setFirmwareVersion`), 0.0.0 by default; `bus.sim`'s
  auxes report the same value.

**[Memory](include/core_os/memory.hpp)**
- ESP-IDF reports the free internal heap, recorded once at boot for the
  core's RAM check. Native is unlimited, or the value a test sets.
- `psramMode()`: None when the build has no PSRAM; NotFound when it looked
  and none came up; otherwise Octal or Quad from the build's
  `CONFIG_SPIRAM_MODE_*`. The core closes the board's
  [pin groups](../core/README.md#pins-and-units) from it at boot. STM32 and
  native report None; a test sets another with `native::setPsramMode`.

**[Capture memory](include/core_os/capture_memory.hpp)**
- ESP-IDF caps the capacity by the requested limit and the largest free PSRAM
  block, or the [internal-memory allowance](capture_limits.json) on boards
  without PSRAM. Allocate the ring at configuration time.
- Native is heap-backed with a [default budget](capture_limits.json),
  adjustable capacity and an injectable allocation failure.

**[OTA](include/core_os/ota.hpp)**
- ESP-IDF: the app-update API writes sequentially to the inactive slot.
  Finish validates the upload. Select commits boot metadata. Confirm marks
  the pending running image valid. `otaImageUnconfirmed()` reads that state
  before the core exists. Adapter errors preserve the IDF cause.
- Native: isolated in-memory slots by default. Vdev can persist selection,
  pending verification and rollback in atomically replaced metadata. Prepared
  uploads expire on reset. Corrupt metadata fails closed. The simulation
  exercises boot state and identity without executing the image.

**[System diagnostics](include/core_os/system_diagnostics.hpp)**
- ESP-IDF samples the fixed task list on the config owner and publishes a
  boot snapshot of the last reset and the small retained fault record when
  available.
- Native exposes configured loop rows without physical stack measurements.

## Native test controls

- [Scheduling and allocation](backend/native/include/core_os/native_task.hpp) supports manual loop and monitor advancement, running a manually scheduled `PeriodicTask` by its name (`runManualTask`, for a task a component owns privately, such as CoreLink's `core_cfg`), requested-affinity observation, and injected task-start, timer-restart and capture-allocation failures. Change scheduling mode or the start observer only while owners are stopped.
- [KV faults](backend/native/include/core_os/native_kv.hpp) distinguish permanent write failure, a single failed write, and a truncated or corrupted blob whose write reports success. A read observer sees the state at each `get`. [Boot controls](backend/native/include/core_os/native_boot.hpp) provide reset and reboot observations.
- [OTA faults](backend/native/include/core_os/native_ota.hpp) can fail before an operation or after durable boot selection. Use the latter to exercise recovery when the caller receives an error after the commit.
