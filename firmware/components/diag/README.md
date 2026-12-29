# Firmware diagnostics

The [code registry](../../../protocol/defs/diag_codes.yaml) defines each diagnostic’s kind, severity and safety flags. Use the [reporting macros](include/diag.hpp) (`DIAG_ERROR`, `DIAG_WARN`, `DIAG_COUNT`, `DIAG_RAISE`, `DIAG_CLEAR`) for records, counters and latched conditions. The [core_os diagnostic sink](../core_os/include/core_os/diag_sink.hpp) passes instance identity through to the same diagnostic table.

## Reporting context

| Code kind | Operation | Execution context |
|---|---|---|
| Record | Report an error or warning. Clear a recoverable record when its condition ends. | Task outside the real-time path. Reporting and clearing can enqueue events. |
| Counter | Add one or more occurrences. The reporter publishes counter deltas periodically. | Real-time safe. |
| Latched condition | Raise a condition or clear it on recovery if the code permits clearing. | Both transitions are real-time safe. Atomic dirty bits signal pending changes to the reporter. |

## The core_os sink

core_os and the layers above it report through
[`core_os/diag_sink.hpp`](../core_os/include/core_os/diag_sink.hpp). diag
depends on core_os and implements it, never the other way round:

- **FreeRTOS** ([diag_sink_freertos.cpp](backend/freertos/src/diag_sink_freertos.cpp)):
  each call forwards to the functions of [diag.hpp](include/diag.hpp).
- **Native:** each program links one of two object libraries itself (simulation/D-78). One that reports doesn't link without it.

  | Library | Holds | Used by |
  |---|---|---|
  | `drivelink_diag_recording` | [diag_sink_native.cpp](backend/native/src/diag_sink_native.cpp): the same slot table and disarm observer, with the calls recorded for the tests ([native_diag.hpp](backend/native/include/core_os/native_diag.hpp)) | `native_tests`, `host_tests`, `vdev_tests` |
  | `drivelink_diag_device` | The FreeRTOS backend above with its `Reporter`, over the [FreeRTOS names of rtos_util](../rtos_util/README.md#freertos-names-in-the-native-build). The program supplies the platform hooks and `diag_platform_config.hpp` | [vdev](../../../host/vdev/README.md), `diag_reporter_tests` |

  [`diag::native::restart()`](backend/native/include/diag_restart.hpp) gives the second one a fresh boot in a
  process that boots several times.

## Reporter and backpressure

The [reporter](backend/freertos/src/diag_reporter.cpp), shared FreeRTOS code behind [platform hooks](backend/freertos/include/diag_platform.hpp) (multi_controller/D-118), sends startup and diagnostic events, answers host queries, and folds UART error counters into periodic updates. Message formats and query semantics live in the [diagnostic wire contract](../../../docs/protocol/diag.md).

The [encoder](src/diag_protocol.cpp) uses the same source, instance and code encoding for records, clears, counter deltas and entry queries.

- **Queued records and record clears:** the reporter peeks at the head and
  removes it only after the link's TX accepts it. A full TX queue leaves that
  event pending for the next pass. The diagnostic queue itself is bounded, so
  a new record can still be dropped at admission.
- **`tryReport()`** leaves a warning with its caller for retry when the queue
  is full. The H723 uses it for each loss that disarmed the core, which it
  counts.
- **Queued queries** are checked against the current connection before
  processing, with a second check at CLEAR.
- **Latched transitions:** each slot tracks pending raise and clear bits.
  Repeated transitions coalesce. If both bits are pending, the reporter emits
  the current state last. If TX fills partway through, it restores only the
  unsent bits.

The Boot event's instance counts and safe-mode flag come from `ReporterConfig::setBoot()` ([diag_reporter.hpp](include/diag_reporter.hpp)), which the targets call with `core::bootSummary()`.

`diag_reporter_tests` ([test_diag_reporter.cpp](../../test/native/tests/test_diag_reporter.cpp)) checks all of this natively, over the real `Link` and with a clock that the test moves.

[Kconfig](Kconfig) (the ESP32-S3 build) controls queue depths and the reporter task. The poll and counter periods are live system settings (`diag.*`): the core hands them over through core_os, and the reporter reads them on every pass.
