# Q4 — Firmware layers and banned calls

The plan for phase Q4 of [Static analysis](roadmap.md#q4--firmware-layers-and-banned-calls),
agreed with the user on 2026-12-25. Progress, results and the handoff are in the PR
description. It implements [design §5](design.md#5-firmware-layers-q4) with D-9 to D-15,
D-26 and D-32 to D-35.

**Goal:** the component cycles are gone, and `tools/layers.py` fails a pull request that
brings one back, breaks a layer or uses a banned call.

**Not in scope:** the wire, any safety rule, the shared warning flags (Q2a), stack frames
(Q2b), wired aux runs (Q8).

| Part | Where | Steps |
|---|---|---|
| 1 | A cloud session | 1 to 7: all code, tests and docs, checked by CI |
| 2 | The bench PC, `/bench-run <pr>` | B0 to B4: Windows native tests and the boards |

## What planning found

A trial scan of the includes on `ba218b8a`, with the moves of design §5 simulated, left no
cycle once these are done as well:

| Finding | Consequence |
|---|---|
| `core_os/mutex.hpp` and `event.hpp` get their state from `core_os/detail/backend_types.hpp`, which also holds the state of `PeriodicTask`, the timers and `KvStore` | The mutex and event state gets its own header in `os_base` (D-32) |
| The STM32 `task_timer.hpp` and `timer_service.hpp`, the seams, `bus_master` and `pin_drive` need `core_os/types.hpp` | `types.hpp` moves to `os_base`, same include path (D-32) |
| The native `Mutex` and `Event` call `recordRealtimeViolation()`, which `core_os` holds | The real-time guard moves to `os_base` too (D-32) |
| The native `skipTime()` and `resetBootClock()` change the offset that `nowUs()` reads | They go to `os_base` with the clock |
| `stm32/core_os` uses `stm32/boot`, `cortex_m7`, `iwdg` and `nor` | A platform backend ranks as layer 6 and counts with its component for cycles (D-33) |
| The STM32 `task_platform.cpp` includes `core_os/types.hpp` for `kOk` only | It returns 0 without the include |
| `diag_observer.hpp` has its own copy of the lock-free test, because "diag cannot depend on core_os" | It can now: it uses `core_os::lockFreeAtomic<T>()` |
| Four header names exist in two components (`app_descriptor.hpp`, `clocks.hpp`, `core_config.hpp`, `diag_codes.hpp`) | The tool resolves an include as the compiler does, not by its name alone (step 4) |

## Part 1 (cloud)

A cloud session can't build ESP-IDF (ci_gate/D-17). `fw-s3-package`, `aux-s3` and
`fw-s3-hil-app` build in CI on a draft, so push after step 1 and after step 2 and read
those jobs before going on. `native`, `aux-native`, `fw-h723`, `aux-f411` and `host-linux`
run in the session ([cloud sessions](../../docs/cloud.md#what-works-where)).

**Rules for the moves:** `git mv`, no change to the code that moves beyond its includes,
and the same include paths for its users. Moves and behaviour changes are separate
commits.

### 1. `os_base`, and `rtos_util` without `core_os`

`firmware/components/os_base/` with a README, in the layout of `core_os`:

| Part | Holds |
|---|---|
| `include/core_os/` | `clock.hpp`, `mutex.hpp`, `event.hpp`, `types.hpp`, `realtime.hpp` |
| `backend/freertos/` | `sync.cpp`, and `core_os/detail/freertos_sync.hpp` behind the new `core_os/detail/sync_types.hpp` (`MutexState`, `EventState`) |
| `backend/native/` | The clock, `Mutex` and `Event` out of `core_os_native.cpp`; `realtime_native.cpp` with `native_realtime.hpp`; `timed_wait`; its own `sync_types.hpp`; a header for `skipTime()` and `resetBootClock()`, which the headers that declare them today include |
| `firmware/platforms/esp_idf/os_base/` | `clock.cpp`, `task_timer.hpp` and `.cpp` |
| `firmware/platforms/stm32/core_os/` (files stay) | `clock`, `timer_service`, `timer_queue`, `task_timer`, `priorities.hpp` and `src/family/`, listed as `os_base`'s in the table |

- **`rtos_util`** gets `backend/freertos/` and `backend/native/` with `rtos_sync.cpp`,
  `stoppable_task.cpp`, `rtos_native.cpp`, `rtos_backend.hpp`, `task_platform.hpp` and
  `tick_util.hpp`. `pool_mutex.hpp` stays in its ESP-IDF folder.
- **The no-op real-time guard** of the devices is in `periodic_task_idf.cpp` and
  `core_os_stm32.cpp`. It becomes one file in `os_base/backend/freertos/`.
- **ESP-IDF:** `os_base` requires `rtos_util`, `freertos` and `esp_timer`. `core_os` and
  `link` require it. The S3 aux target adds the folder to `EXTRA_COMPONENT_DIRS` and
  still doesn't link `core_os`.
- **STM32:** a new `drivelink_stm32_os_base_library(FAMILY FREERTOS)` in
  `drivelink_stm32.cmake` compiles `sync.cpp`, `clock.cpp`, `timer_service.cpp` and
  `task_timer.cpp` and links `drivelink_stm32_boot`. `drivelink_stm32_rtos_util_library()`
  keeps the tasks and drops both. The H723 and the F411 call both functions.
- **Native:** `realtime_native.cpp` replaces `operator new` and wraps `malloc`. Its object
  must not be pulled into a program that isn't linked with `--wrap`: keep it a file of its
  own, apart from the clock.

*Tests:* the native and aux-native tests of the clock, sync, tasks, timers and the
real-time guard, unchanged but for include paths.

### 2. `diag` above `core_os`

- `diag_sink_freertos.cpp` moves to `diag/backend/freertos/`. `diag` depends on `core_os`
  for the interface `core_os/diag_sink.hpp`, which stays where it is.
- The native sink (the recording, the slot table and the disarm observer) leaves
  `core_os_native.cpp` for `diag/backend/native/`, with `core_os/native_diag.hpp` under the
  same include path.
- The mapping from `esp_err_t` to `ErrorCategory` moves from `diag` to `core_os`'s ESP-IDF
  backend. `ota_idf.cpp` and `diag_platform_idf.cpp` use it there.
- `core_os_idf.cpp` loses its unused `diag.hpp`, the ESP-IDF `core_os` its
  `PRIV_REQUIRES diag`, and the native `drivelink_core_os` its link to `drivelink_diag`.
- **Linking:** `core_os` still calls functions that `diag` defines. `core` depends on both
  and refers to the same object, which should pull it in. If a link fails, use
  `WHOLE_ARCHIVE` on `diag` (as `module_adapters_idf` does) or a link group in the
  program. Never bring back a dependency of `core_os` on `diag`.

*Tests:* the native diag, safety, OTA and vdev tests, unchanged. The disarm handler's
install, notify and clear must keep their order: compare the moved code with a diff that
ignores moves (`git diff --color-moved`).

### 3. The known deviations

- **Tasks:** the F411's console task starts through `rtos_util::StoppableTask`, with the
  same name, stack bytes and priority, before the scheduler, as `h723_main` does. It feeds
  the watchdog: a failed start still ends in `auxF411Fault()`.
- **Atomics:** `diag_observer.hpp` and `usb_lifecycle.hpp` use `lockFreeAtomic<T>()`.
- **Ticks (D-34):** every `pdMS_TO_TICKS` becomes `msToTicksCeil`. For a multiple of 10 ms
  the value is the same: all fixed delays, and the link worker's 100 ms wait. The timeouts
  of the two `drain()` implementations come from the caller and now round up. List each
  changed line with its value before and after in the PR.

*Tests:* a native test that `msToTicksCeil` equals the old formula for the fixed delays,
and the existing USB lifecycle and diag tests.

### 4. `tools/layers.py` and `tools/layers.yaml`

Python with PyYAML, as `gen` uses. It reads the tracked and the untracked files
(`git ls-files --others --exclude-standard` too) and takes seconds.

| Part of the table | Holds |
|---|---|
| Rows | Folder, kind (component, backend of a component, not a component), layer, and the files where one folder serves several components |
| Exceptions | `from`, `to`, the headers, a reason |
| Supplied headers | Name, owner, providers |
| Outside headers | The prefixes and names of ESP-IDF, HAL and CMSIS, FreeRTOS, vendor and generated headers, by group, so that rule 6 can name the group |
| Banned calls | Pattern, where it applies, the files that may use it with a reason, the replacement, the document |

- **Includes** resolve in the including file's folder, then in the include folders of its
  own component, then in those of the others. Two components left over is an error.
  Comments and strings don't count.
- **CMake:** `REQUIRES`, `PRIV_REQUIRES`, `target_link_libraries`, source paths and
  include paths into another component. A path to a folder whose files are split over
  components (`stm32/core_os`) is no dependency on its own; the includes decide.
  A CMake construct the tool can't read is an error, not a skip.
- **Cycles** are looked for with each backend merged into its component (D-33).
- **Banned calls** are those of design §5 with D-34. Tests, `fixture/` and `host/vdev/`
  are not scanned.
- **Output:** `file:line: rule: message`, the fix or document, all findings in one run.
  Exit code 1 on a finding.
- **The exception list** starts from design §5's table. The trial found the same pairs in
  layers 1, 3, 5 and 7. Write each reason from the code, and tell the user about any pair
  that design §5 doesn't expect instead of adding it.

*Tests:* `tools/tests/test_layers.py` builds small trees in a temporary folder, one
passing and one failing case for each item of the roadmap's test list, and also:
- a cycle that exists only through a platform backend;
- two components with a header of the same name;
- a header in a folder split by files;
- a banned call in a comment, which passes;
- the repository itself, with no finding.

### 5. The `layers` check

- `plan_layers` and a `Check` with the inputs of design §5; `layers` joins `QUICK`.
- A CI job `layers` on a plain runner, as `docs` has: its entry in `CI_JOBS` (it runs on a
  draft), in `ci.yml` and in `needs` of `ci-passed`. Its row in `development.md` and
  `.vscode/tasks.json`.
- **Q1 (PR 473) also adds a check and a job.** Whoever merges second takes both.

*Tests:* `test_affected.py`: a change in each covered area selects `layers`: a main
component, a platform, a target, `aux_controller/`, `protocol/`, `hwcaps/`, `cmake/`, the
table, the tool and its test. `test_workflows.py` as it is.

### 6. Paths that name the moved files

A path that is left out makes a stale pass count, so search for each old path.

- `tools/validation/checks.py`: `AUX_SEAM_INPUTS`, `H723_INPUTS`, `AUX_F411_INPUTS`,
  `aux-s3` and `fw-s3-hil-app`.
- `tools/hil.py`: `AFFECTED_RULES`, with `os_base` in the rule that holds `rtos_util`, and
  the cases in `tools/tests/hil/test_runner.py`.
- `tools/agent_docs.yaml`: the new ESP-IDF backend folder.
- `tools/dup/baseline.yaml` through `python tools/dup.py update`: moves only, no new
  copy accepted.

*Tests:* the validator's and the runner's tests, with a case for `os_base`.

### 7. Docs, sizes and hand-over

- `firmware/README.md` describes the layers and the table. The steps go into
  `docs/adding-a-target.md` and `docs/adding-a-module.md`.
- READMEs of `os_base`, `core_os`, `rtos_util`, `diag`, `link`, the two platforms and the
  aux runtime; `firmware/components/CLAUDE.md` and the tick rule in `firmware/CLAUDE.md`;
  the index `docs/README.md`.
- **Sizes** of every image before and after, from the CI logs of `main` and of the PR
  (`binary size` for ESP-IDF, the `size` lines for STM32). The S3 image must come from CI
  on both sides: its size depends on the build folder (issue 429). A growth of more than
  256 bytes is explained.
- **The checklist:** a Q4 section in the [hardware checklist](../hardware-checklist.md)
  naming Q8, with pass criteria: the H723 with the F411 and the S3 aux, the S3's generic
  image, the UART HIL app and the fixture cases.
- Label the PR `ci:affected`. That runs the Windows host build, which compiles the moved
  Windows branches of the native backend. When it is green, tell the user that Part 2 can
  start. The PR stays a draft.

## Part 2 (bench PC, `/bench-run`)

Bare boards, no motor and no driver supply (D-35). Run from the PR's branch with a clean
checkout. Fixes go to the same branch.

- **B0. Windows.** `python tools/dev.py native test` and `aux-native test` for the clock,
  sync, timer and diag cases: CI runs the native tests on Linux only.
  `python tools/doctor.py --for bench`.
- **B1. ESP32-S3.** `python tools/hil.py run --suite bare-bench` with `--ota-baseline`
  (this branch's normal r8-xip image) and `--ota-candidate` (its distinct image from
  `bench_fw.py ota-image`), as in the
  [OTA procedure](../../host/README.md#ota). It covers ARM, DISARM, the
  watchdog, crash recovery, timing, stacks, and OTA with confirm and rollback.
- **B2. STM32H723.** `python tools/hil.py run --board h723 --suite bare`. Its cases don't
  raise a diagnostic that blocks ARM, so also `aux_bus_bench.py --main h723
  --confirm-bare-board`: a missing node blocks ARM. The aux lines must be disconnected;
  ask before it drives pins.
- **B3. STM32F411 on USB alone.** `python tools/bench_fw.py f411` (ROM DFU by hand). The
  console prints its identity, boot line and a heartbeat each second for five minutes
  without a reset. Then `--startup-test hang`: the watchdog resets the board again and
  again. Restore the normal image.
- **B4. Record.** Normal images and layouts restored, a row for each run in the hardware
  log, the board state, and the numbers in the PR.

**Pass:** every suite passes. Each task keeps more than 1 KB of stack free, and no mark is
more than 256 bytes worse than its baseline. The console's heartbeat shows more than 1 KB
free for `console` and `timer_service`.

**A board that is missing** (the F411 was off the bench on 2026-12-25) defers its step to
Q8 through the hardware checklist. It doesn't hold the PR.

## Gate

The affected CI jobs, which are all of them, on `amd64`. No `ci:full`. Part 2.

## Exit criteria

- `python tools/layers.py` finds nothing, and no cycle, exception without a reason or
  unused exception exists.
- Each rule has a test that fails as it should.
- `quick` still takes about a minute. The PR records the time `layers` adds.
- Users of the moved interfaces keep their include paths.
- B0 to B4 passed or deferred by name.

**Size:** about 2000 to 2500 lines, without counting moved files. Difficulty 7,
importance 9.
