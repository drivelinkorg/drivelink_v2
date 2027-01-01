# rtos_util

Tasks and synchronization for the shared firmware. The rules for using them
are in [firmware/CLAUDE.md](../../CLAUDE.md#real-time-and-lifecycle-constraints).

- The [FreeRTOS backend](backend/freertos/) uses statically backed queues and
  semaphores, with task creation from the platform
  ([ESP-IDF](../../platforms/esp_idf/README.md#rtos_util),
  [STM32](../../platforms/stm32/core_os/README.md)).
- The [native backend](backend/native/) uses desktop threads, and has the
  [device time](#device-time-in-the-native-backend) of the native tests and vdev.
- It is the lowest of the OS components and depends on no other one. The clock,
  mutex, event and `TaskTimer` on top of these tasks are in
  [os_base](../os_base/README.md).

## StoppableTask ([`stoppable_task.hpp`](include/stoppable_task.hpp))

Owns one task with a cooperative stop and a real join, so a task is never deleted mid-body (for example while holding a mutex) and its handle is never used after it is gone. Not copyable or movable; the object must outlive the task, and its destructor calls `stop()`.

| Call | Contract |
|---|---|
| `start(name, stack, priority, body[, core_id])` | Creates the task, optionally pinned to `core_id`. Returns `ESP_ERR_INVALID_STATE` if already running, `ESP_ERR_INVALID_ARG` for an empty body or invalid core, `ESP_ERR_NO_MEM` if creation fails. |
| `requestStop()` | Sets the stop flag and wakes the body if it sleeps in a helper or `ulTaskNotifyTake()`. Does not wait; safe when not running. |
| `stop()` | `requestStop()`, then waits until the body returns and deletes the task. Idempotent. Waits as long as it takes, waking the body again every second and logging nothing, so every blocking wait in the body must be bounded. Never call it from the task itself. |
| `stopRequested()`, `isRunning()` | The body polls `stopRequested()` and returns once it is true. `isRunning()` is true from a successful `start()` to the end of `stop()`. |
| `sleepFor(ticks)`, `sleepUntil(last_wake, period)` | Body only. Return false early on a stop request. `sleepUntil` has `vTaskDelayUntil` semantics and treats a period of 0 as one tick, so it cannot spin. |
| `notify()`, `stackHighWaterMark()` | Wake the task (`xTaskNotifyGive`; no-op when not running) and report its minimum free stack in bytes (0 when not running). Do not call either concurrently with `stop()`. |

## Queue storage and pool mutexes

`queueStorageFits(storage_bytes, item_size)` ([`rtos_sync.hpp`](include/rtos_sync.hpp)) is `Queue`'s precondition on every backend: the storage holds a whole number of items, at least one. The FreeRTOS and native queues assert it.

[`poolMutex<Pool>()`](../../platforms/esp_idf/rtos_util/include/pool_mutex.hpp) is the ESP-IDF HALs' pool mutex (MCPWM in [motor_hal](../../platforms/esp_idf/motor_hal/README.md), LEDC in [servo_hal](../../platforms/esp_idf/servo_hal/README.md), PCNT in [rotary_encoder_hal](../../platforms/esp_idf/rotary_encoder_hal/README.md)): one mutex per pool type, made on first use by a function-local static, so two first allocations can't race.

## FreeRTOS names in the native build

[`backend/native/freertos/`](backend/native/freertos/) gives native programs the few FreeRTOS calls that [diag](../diag/README.md)'s shared backend makes, over the native backend (simulation/D-34). It is a library of its own, `drivelink_rtos_util_freertos`, for the programs that build that backend.

| Call | Native behavior |
|---|---|
| `xQueueCreateStatic`, `xQueueSend`, `xQueuePeek`, `xQueueReceive` | A FIFO on the caller's storage. Only a timeout of 0; another one asserts |
| `ulTaskNotifyTake` | Waits in device time for the notification of the `StoppableTask` that runs the calling thread, and asserts elsewhere. One notification can be pending, so it returns 0 or 1 |
| `vTaskDelay` | Sleeps in device time |

`configTICK_RATE_HZ` is 100, as on every target. A tick is 10 ms here and in `rtos_util`'s native `Tick` 1 ms.

## Ticks ([`tick_util.hpp`](backend/freertos/include/tick_util.hpp))

`msToTicksCeil(ms)` rounds up, so any `ms > 0` waits at least one tick. `pdMS_TO_TICKS` rounds down, and with the 10 ms tick any value below 10 ms becomes no wait at all.

## Device time in the native backend

[`device_clock.hpp`](backend/native/include/rtos_native/device_clock.hpp) gives the time that the native
backends of this component, [os_base](../os_base/README.md) and [core_os](../core_os/README.md) read and wait on. It
is the PC's steady clock, unless the clock waits (`setClockWaits(true)`; vdev does, the native tests don't). Then
the periodic tasks and timers that start hold it (simulation/D-35), so a pause of the PC is slower time and not a missed period:

- **Limit.** Device time stops at the earliest next deadline of a holder. While that body runs, time
  goes on by a quarter of its period at the most, so a pause in its middle isn't a long tick, which a bus's
  [loop budget](../mod_bus/README.md#loop-budget) would count as overload. A holder that stops has no limit.
- **After a pause** time catches up 20 ms at the most, in one jump, and drops the rest, so device time can fall behind the PC's for good.
- **Between `beginSteady()` and `endSteady()`** no more device time goes by since the first than PC time. The lag from
  before is caught up at the end, or after 20 ms, as far as the limit of a pause allows. vdev calls them around a time ping (simulation/D-109).
- **A timed wait in a body** lets time go on until the wait ends. The periods that go by count, as on a device.
- **A body that spins on the clock** (5000 reads in a row of a time that it holds itself) is released until it ends
  (simulation/D-80). An injected stall does that, and the monitor has to see it.
- **A body that hangs** without reading the clock (an endless loop, a lock whose owner sleeps in device time) stops
  time for all. The threads that wait for held time count how long, and release it after 3 s (simulation/D-85). A look
  counts 20 ms at the most, so a halted process isn't taken for a hang.
- **A body's run time** reads as a quarter of its period at the most, unless it waits, spins or hangs. A tick that
  only computes for too long is therefore never over its budget here.
- **A task wrapped by `wrapPeriodicTask()`** and a one-shot timer hold nothing, and wait in device time.

The rule itself is [`clock_rule.hpp`](backend/native/include/rtos_native/clock_rule.hpp), without threads. A thread that waits for a
held deadline is woken when a limit moves, and looks again after 1 ms in any case.
