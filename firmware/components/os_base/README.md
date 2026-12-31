# os_base

The clock, mutex, event, `TaskTimer` and real-time guard that every image can
link: the ones with [core_os](../core_os/README.md), and the aux images and the
UART HIL app, which leave out its storage, OTA and PSRAM. It sits between
[rtos_util](../rtos_util/README.md), whose tasks it uses, and `core_os`, and
depends on nothing above it (static_analysis/D-26, static_analysis/D-36). The
[public headers](include/core_os/) keep their `core_os/` include path and
namespace.

| Backend | Supplies | Selected by |
|---|---|---|
| [Shared FreeRTOS](backend/freertos/) | `Mutex` and `Event`; the guard's no-op | Every target |
| [ESP-IDF](../../platforms/esp_idf/README.md#os_base) | Clock and `TaskTimer` on `esp_timer` | The [IDF component](CMakeLists.txt) |
| [STM32](../../platforms/stm32/core_os/README.md) | Clock, timer service and `TaskTimer` on TIM5 | `drivelink_stm32_os_base_library()` in [drivelink_stm32.cmake](../../platforms/stm32/cmake/drivelink_stm32.cmake) |
| [Native](backend/native/) | All but `TaskTimer`, on desktop threads | The [native build](../../test/native/CMakeLists.txt) and vdev |

## Mutex, event and clock

| Header | FreeRTOS | Native |
|---|---|---|
| [`mutex.hpp`](include/core_os/mutex.hpp) | A static mutex semaphore. A real-time path may use `tryLock()` only. | A `std::mutex` whose `lock()` reports to the guard. |
| [`event.hpp`](include/core_os/event.hpp) | A static binary semaphore coalesces signals. A positive timeout rounds up to ticks with an extra tick for the minimum delay. | A flag and condition variable coalesce signals. Signalling briefly acquires the event mutex. |
| [`clock.hpp`](include/core_os/clock.hpp) | The monotonic ESP timer, or TIM5. | A steady clock with the offset that [tests and the vdev move](backend/native/include/core_os/native_clock.hpp). |
| [`types.hpp`](include/core_os/types.hpp) | `Err`, the callback types, `NonCopyable` | The same |

Each backend supplies the state of the mutex and event in
`core_os/detail/sync_types.hpp`.

## TaskTimer ([`task_timer.hpp`](../../platforms/esp_idf/os_base/include/task_timer.hpp))

An `esp_timer` with task dispatch and `skip_unhandled_events` whose callback only notifies a [`StoppableTask`](../rtos_util/README.md#stoppabletask-stoppable_taskhpp). A periodic timer wakes the task repeatedly. A one-shot timer schedules a wake for a deadline the task owns. The destructor calls `destroy()`.

| Call | Contract |
|---|---|
| `create(task, name)` | Creates the stopped timer; `task` and `name` must outlive it. `ESP_ERR_INVALID_STATE` if already created. |
| `start(period_us)`, `setPeriod(period_us)` | `start` fires every `period_us`, restarting with the new period if running; 0 is `ESP_ERR_INVALID_ARG`. `setPeriod` restarts a running timer or stores the period for the next `start`; on error the old period stays. |
| `startOnce(delay_us)` | Replaces any scheduled wake with a single wake after `delay_us`. Returns errors without logging. `periodUs()` returns 0 in one-shot mode. |
| `stop()` | Stops firing. Idempotent; does not wait for an in-flight callback, which only notifies. |
| `destroy()` | Stops, waits out an in-flight callback, then deletes the timer, so nothing touches the task afterwards. Idempotent, also when `create()` never ran or failed. |

Calls may come in any order between `create()` and `destroy()`. The owner serializes them; the callback is safe alongside any of them.

The [H723 TaskTimer](../../platforms/stm32/core_os/include/task_timer.hpp)
uses the same lifecycle with TIM5 interrupts and `core_os::Err` results.
Its `takeElapsed()` returns the coalesced period count after a notification.
Destroy it before stopping the task whose handle it uses.

## Real-time guard

[RealtimeScope](include/core_os/realtime.hpp) instruments native execution; on
the targets the guard is a no-op.

- It counts C++ allocation, project C allocator calls routed through linker
  wrappers, blocking mutex acquisition, event waits and KV operations. The
  wrappers use `--wrap`; on Windows they look up the C runtime's functions at
  run time, since lld's MinGW `--wrap` also redirects the import pointer.
- Native tests can install a
  [violation sink](backend/native/include/core_os/native_realtime.hpp).

## Native backend

- A program that links the library also passes
  `-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc`: the guard replaces
  `operator new` and defines those wrappers. A program that needs only the types
  takes the include directory.
- Timed waits go through
  [TimedWait](backend/native/include/core_os/detail/timed_wait.hpp). On Windows
  it uses a high-resolution waitable timer, because MinGW ends a timed condition
  variable wait on a 15.6 ms step whatever timer resolution the process requests
  (ci_gate/D-19).
- `nowUs()` and the timed waits follow the
  [device time of rtos_util](../rtos_util/README.md#device-time-in-the-native-backend). `setClockWaits()`
  ([native_clock.hpp](backend/native/include/core_os/native_clock.hpp)) makes it wait for the loops, and
  `skipTime()` and `resetBootClock()` move `nowUs()` alone.
