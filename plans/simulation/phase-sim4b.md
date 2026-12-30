# SIM4b — The device's diagnostics reporter in vdev

[Roadmap](roadmap.md#sim4b) · Design [§9](design.md#the-devices-own-link-and-reporter) · Decisions D-34, D-75 to D-79 ·
[SIM4a's plan](phase-sim4a.md), its PR [#564](https://github.com/drivelinkorg/drivelink_v2/pull/564)

**Two parts.** Part 1 is the code, in a cloud session. Part 2 is a short run on the user's Windows PC with `/bench-run`, without a board (D-77).
**No firmware source changes** (D-4, workflow.md): below `firmware/components/` only `backend/native/`, the native branches of
CMake files and READMEs. If a step seems to need more, stop and ask the user.

**Size:** about 1,700 changed lines (*estimate*), one PR. D 6, I 7.

## What is there (2026-12-29, `8529e930`)

| Piece | Today | Afterwards |
|---|---|---|
| `diag/backend/freertos/src/` (`diag.cpp`, `diag_reporter.cpp`, `diag_sink_freertos.cpp`) | Built for the S3 and H723 only | Also in vdev and in a native test program, unedited |
| `host/vdev/src/reporter.*` | vdev's own reporter, on its main thread, with a queue of 128 records | Deleted, with `diag::count` and `diag::activeErrorCount` in it |
| `diag/backend/native/src/diag_sink_native.cpp` | Part of `drivelink_diag` in every native build | A library that a program chooses |
| `setDiagSinks()`, `ReportSink`, `CountSink` in `native_diag.hpp` | Used by vdev alone | Deleted |

What the three sources call: `xQueueCreateStatic`, `xQueueSend`, `xQueuePeek` and `xQueueReceive` with a timeout of 0,
`vTaskDelay`, `ulTaskNotifyTake`, and `rtos_util::msToTicksCeil`. The platform supplies `diag_platform.hpp`'s four functions and
`diag_platform_config.hpp`.

## Part 1: steps

### 1. FreeRTOS header in the native backend of `rtos_util`

- `freertos/FreeRTOS.h`, `freertos/queue.h` and `freertos/task.h` in a folder of their own below `rtos_util/backend/native/`, with one source, as a
  library of their own. Only the programs that build the reporter link it: `stm32_timer_service_tests` has another `FreeRTOS.h`, and `native_tests` needs none.
- Only the calls listed above. Other timeouts than 0 on a queue aren't supported and assert. `configTICK_RATE_HZ` is 100, as on every
  target, so waits round as on a board. The native `rtos_util::Tick` is 1 ms: convert.
- `ulTaskNotifyTake()` waits on the notification of the `StoppableTask` that runs the calling thread. The native `StoppableTask::start()` records that in a
  thread-local pointer. The shared headers `rtos_sync.hpp` and `stoppable_task.hpp` stay as they are.
- `tick_util.hpp` is the device's file. Its folder also holds the device's `rtos_backend.hpp`, which must not hide the native one, so don't put that
  folder on the include path: a forwarding header beside the new ones is enough.
- **Tests** (in the program of step 3): FIFO order over the end of the storage, peek leaves the item, a full queue refuses, an empty one gives nothing; a
  notification before the wait and one during it end it; a wait without one ends by its timeout; `stop()` ends a wait.

### 2. The program chooses its diagnostics sink (D-78)

- In the native branch of `diag/CMakeLists.txt`, `drivelink_diag` keeps `diag_protocol.cpp` and `diag_table.cpp`. Two more libraries hold a sink each:
  the recording one, and the device's (`diag_freertos_sources`). Make them object libraries, so that the order of archives never decides which sink a program gets.
  The program that links the device's one supplies the platform functions and `diag_platform_config.hpp`.
- The branches for ESP-IDF and `DRIVELINK_DIAG_FREERTOS` (H723) don't change.
- `drivelink_native_core` (`host/vdev/CMakeLists.txt`) is linked by `host_tests` and `vdev_tests` too. It loses the sink, and each program names its own: they keep the
  recording one, vdev gets the device's.
- **`diag::native::restart()`** in the native backend, linked with the device's sink. vdev boots several times in one process, and the statics of `diag.cpp` would
  outlive the reboot. It calls `diag::init()`, takes the disarm handler out, empties the queue (`detail::popEvent()`), builds the slot table anew in place
  (`detail::table()`, instance slots included) and sets both periods to their defaults. It needs that no core, loop or reporter runs.
- **Tests:** the native and host suites pass unchanged. In step 3's program: after `restart()` nothing of the last boot is listed, queued, latched or blocking ARM, and
  instance slots are free again.

### 3. `diag_reporter_tests`

A new program in `firmware/test/native/CMakeLists.txt` with `add_test`: the device's sink, the production `Reporter`, the native `Link`, and the `Transport` of
`core_link_rig.hpp`. That header includes `core_link_platform_config.hpp`; share it rather than copy it. Each case starts with `restart()`.
Drive the reporter by its settings and by conditions, never by a fixed time (`firmware/test/CLAUDE.md`).

| Group | Cases |
|---|---|
| Boot | First event, once, with reset reason, instance counts and safe mode. Records from before the reporter follow it with the time of their report |
| Records | Severity, source, instance, code, raw error, category, both arguments. A record that clears: Cleared follows once, a second clear sends nothing |
| Latched | Raise and clear before the reporter wakes: both go out, the present state last. Repeats coalesce but count. An instance has its own slot |
| Counters | Delta since the last event and the total. No event without a change. A new period takes effect while the reporter runs |
| Full queue | The 17th record is dropped and counted as `RecordDropped`. `tryReport()` leaves the record with its caller and raises nothing |
| Full link | Record, latched bits and counter deltas stay pending while the TX pool is full and go out once each afterwards. The sequence numbers have no gap |
| Flags | Event and info flags are 0. The state bits occurred and active follow raise, clear and Clear |
| Queries | GetInfo; GetEntries over more than one page; Clear for occurred, for counts and for both, with active conditions kept; an unknown op; a malformed body; a query of a closed connection has no effect; a full query queue counts `QueryDropped`; a reply that finds no buffer counts `EventTxDropped` |
| Link errors | A frame with a wrong CRC appears as a counter |
| Safety | The disarm handler runs for a code that disarms, also when the slots have run out; `blocksArm()` and `disarmsActive()` follow raise and clear; no call after the handler is taken out |

### 4. vdev runs the device's reporter

- `diag_platform_config.hpp` for vdev: 16 records, 2 queries and the payload as on both boards. The hooks: `core_os::nowUs()`, vdev's version string, the reset
  reason 4 (panic) after a simulated crash and 0 otherwise (D-79), and `ErrorCategory` Ok for 0, Fail otherwise, as today.
- **Boot order** as on the boards: `restart()`, core, link, `CoreLink`, then `Reporter` with `core::bootSummary()`. A PTY client that stays over a reboot gets its port opened before
  the reporter starts: else the first try fails and Boot comes 100 ms late. **Shutdown** ends the reporter after `port.interrupt(true)` and before the `Link`; `Link` aborts on a
  registration that is left.
- `reporter.*`, the `queries` registration of `Server`, `reporter->tick()` and the two `diag` functions go. The check of real-time violations in `Server::tick()` stays.
- **Boot over TCP is lost (D-75).** A client treats Boot as a reboot and fails its open requests. `FrameFaults` loses the one Boot event of a boot, unless a PTY client was there at the
  reboot. That is what clients see today: none over TCP, none on a PTY at vdev's start, one on a PTY after a reboot. It isn't a scenario and appears in no count of `stats`.
- **Tests:** `vdev_tests` for the filter (only Boot, only one, other diagnostic events pass, other frames pass); all host, GUI, agent, ROS and HIL suites without a weaker assertion.
  A test that has to change is named in the PR with its reason.
- **To check:** `integration.py` expects the record of a failed SAVE in the CLI's envelope. The CLI waits 250 ms for it, the reporter polls every 20 ms.

### 5. Proofs (D-76)

- `host/test/hil/test_diag_reporter.py`, vdev only, marked like `test_core_link.py`: a frame with a wrong CRC is counted in `diag-entries` as `uart_comm.CrcError` (vdev's old reporter never did that); the scenario
  `fault` sends a Record and `fault-clear` a Cleared; `diag-clear` zeros the counts and keeps an active condition. If the coverage check asks for it, `coverage.toml` gets its item.
- About 12 entries in `tools/faults/catalog/core.yaml`, next free numbers. At least one for each of: Boot, the time of a record, a cleared record, the order of latched transitions, latched
  bits kept on a full link, a record kept on a full link, `RecordDropped`, the counter delta, link errors, each of the three queries, and the disarm handler. Two or three also name a case of the HIL file.
- A fault is one that could happen, planted in `diag.cpp`, `diag_reporter.cpp` or `diag_sink_freertos.cpp`. `covers` stays empty with a reason: SIM9 breaks the hardware cases down.
- Each entry is run and seen to hold before it is committed: `python3 tools/faults.py run FC-CORE-..`.

### 6. Documents

- READMEs of vdev (table of sources, Diagnostics, reset reason, Boot over TCP against the H723), `diag`, `rtos_util` and `host/test`; `host/CLAUDE.md` (vdev: no reporter of its own);
  the sentence on vdev in `docs/protocol/diag.md`; comments that say that the backend isn't built natively (`core_link_platform_vdev.cpp`, `core_link_platform_native.cpp`, `firmware/test/native/CMakeLists.txt`).
- `tools/layers.yaml` and `tools/dup/baseline.yaml` as their checks ask; `docs/development.md` where it lists the native programs.
- Roadmap notes for SIM5 (the reporter's wait and the shim's delay are timed waits that its clock has to cover) and SIM9 (the entries that exist).

## What changes in vdev's behavior

- 16 records wait instead of 128. One more is dropped and counted, as on the boards.
- Link errors appear among the counters. `diag.poll_ms` and `diag.counter_period_ms` take effect.
- A third waiting query is dropped and counted.
- After a client connects, waiting events can take 100 ms and a poll to arrive.
- The reset reason after a simulated crash is 4 instead of 1.

## SIM7

PR [#565](https://github.com/drivelinkorg/drivelink_v2/pull/565) is open and also edits vdev's `main.cpp` and `CMakeLists.txt`. Neither phase needs the other; the one that merges second takes `main` in. Watch
for `drivelink_vdev_models`, which links `drivelink_native_core` publicly into vdev: no sink may come in that way. Its test program `vdev_model_tests` then names the recording sink itself.

## Part 2 (the user's Windows PC, `/bench-run`, no board)

CI runs the native tests only on Linux, and threads and waits behaved differently on Windows before (#544, SIM4a's note for SIM5).

- **B0.** `python tools/dev.py native test`: builds without a warning, every program passes.
- **B1.** `diag_reporter_tests` 100 times with 14 busy processes beside it, as the script in PR [#548](https://github.com/drivelinkorg/drivelink_v2/pull/548) does: no failure. The PR names the time.

## Gate

Affected CI jobs, on the draft with the label `ci:affected` once Part 1 is done. No `ci:full`, no board. The PR names what the new tests add to the CI time ([design §13](design.md#13-targets-and-limits)).

## Exit criteria

- vdev builds `diag.cpp`, `diag_reporter.cpp` and `diag_sink_freertos.cpp`. A search finds no second reporter or encoder of diagnostic events in `host/vdev/`.
- Every group of step 3 has its cases, and every entry of step 5 holds.
- No file that a device image builds has changed: `git diff origin/main` names below `firmware/components/`, `firmware/platforms/` and `firmware/targets/` only native backends, CMake files and
  READMEs, and in the CMake files only what native builds read.
- All suites pass without a weaker assertion. Part 2 has passed.
