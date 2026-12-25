# Static analysis — Design

Mechanical mistakes should fail in the compiler or in CI, not on the bench or in
review. This initiative adds the missing checks to the validator the repo already
has. Decisions are in [decisions.md](decisions.md), phases in
[roadmap.md](roadmap.md).

**Out of scope:** the items D-1 names, formatting rules, and any change to the wire or
to a safety rule.

## 1. What exists and what is missing

From an audit of `74691afc` on 2026-12-25.

| Area | Today | Missing |
|---|---|---|
| Warnings | `-Wall -Wextra -Werror` nearly everywhere; any `warning:` fails a firmware build | `-Wconversion -Wshadow` outside `aux_controller/`. Four CMake files switch off `-Wsign-compare` |
| Stack | A frame limit in the F411 bootloaders; stack marks on the bench | A compile-time limit elsewhere |
| Results | Nothing | `core::Status`, `link::Result` and the update results can be dropped silently |
| C++ analysis | None | clang-tidy, complexity |
| Sanitizers | A ThreadSanitizer build of the host tests, run by hand | Address and undefined behaviour; any of them in CI |
| Layers | Rules in the `CLAUDE.md` files | A check |
| Python, shell, workflows | Unit tests | Lint |
| QML | Import rules, GUI tests | qmllint |
| Size | Limits per image | A trend of flash, RAM and stack |

**What this can't find.** The most serious past bugs were ordering and
state-machine errors, such as a tick in flight that reopened an output after a stop.
Tests, HIL and review stay the defence there. A frame limit would have caught two past
bugs: the F411 bootloader's 17.4 KB frame on a 12 KB stack (`7f8a23af`) and the 2,240
byte frame that left the H723's main task 840 bytes (`76894409`).

## 2. How the checks fit together

| Stage | What runs | Blocks |
|---|---|---|
| Any build | Shared warnings, `[[nodiscard]]`, frame limit | Yes, as compile errors |
| `quick` | `layers`, `lint` | Yes, in CI |
| Pull request | The same, clang-tidy, qmllint, CodeQL for Python, JavaScript and workflows | Yes |
| Nightly | Sanitizers; clang-tidy on everything; the size and stack trend | No, except that a sanitizer failure opens an issue |
| Weekly | CodeQL for C++ | No |

- **One system** (D-20). Each check is one `plan_*`, one `Check` and one CI job entry in
  `tools/validation/`. `CI passed` stays the only gate.
- **One rule, one tool** (D-22):

| Finding | Owner | Not used for it |
|---|---|---|
| Narrowing, signedness, shadowing | The compilers, which see the real targets | clang-tidy's narrowing checks |
| Dropped results of our own types | `[[nodiscard]]` | clang-tidy's unused-result check |
| Complexity of C++ | clang-tidy | jscpd's health score stays a nightly overview |
| Copies | The `dup` gate | Code scanning (D-17) |
| Includes, layers, banned calls | `layers` | clang-tidy |

- **Findings.** Each check prints `file:line: rule: message` and the fix or the document
  that explains the rule, in its `build/validate/<check>.log`. An agent then needs no
  tool-specific knowledge.
- **Tools are pinned** where the CI images and the setup scripts pin theirs, found
  through `tools/validation/workspace.py`, and reported by `doctor.py`.

## 3. Compiler policy (Q2a, Q2b)

One CMake helper holds the flags of all first-party C++: firmware, aux, the shared
libraries, host, fixture and tests. It replaces the copies in the CMake files. Vendor
code keeps its own flags.

- **Warnings:** `-Wall -Wextra -Werror -Wconversion -Wshadow -Wdouble-promotion
  -Wsign-compare`. `-Wno-sign-compare` goes. `-Wno-unused-parameter` goes too if the
  number of findings allows it; Q2a measures that.
- **Measured** with the extra flags: 32 findings in the native firmware build (149
  files) and 46 in the Windows host build (188 files, one not compiled by the trial).
  Tests, the agent, ROS and the Arm and Xtensa compilers are not measured.
- **`[[nodiscard]]`** on `core::Status`, `link::Result`, `fw_update::Result`,
  `stm32_nor::Result` and other first-party result types. A trial on 105 files found
  one dropped result (`core/backend/freertos/src/core_link.cpp`). An intended discard is
  `(void)`; a new one needs an evident reason.
- **Frames:** `-Wstack-usage=1024` (D-8) on the S3, S3 aux, H723 app and loader, F411 app
  and bootloaders, and the fixture. The bootloaders' own larger limit goes.

The H723 has 1,357 functions, of which 6 are over the limit:

| Function | Bytes |
|---|---|
| `checkLayout` in `hwcaps/src/checker.cpp` | 2,344 |
| `encodeEntriesPage` in the diag reporter | 1,880 |
| `sendCounterDeltas` in the diag reporter | 1,512 |
| `runBoot` in `fw_update` | 1,400 |
| `decodeReply` in the aux link codec | 1,136 |
| `decodeState` in the aux link codec | 1,128 |

A frame shrinks by passing a buffer in, or by using storage the owner already has.
Moving a buffer to `static` needs a look at reentrancy. The limit is per function; the
sum over a call chain stays with the bench's stack marks.

## 4. Sanitizers (Q3)

A nightly workflow, run by hand too:

| Suite | Undefined behaviour | Address | Thread |
|---|---|---|---|
| `native`, `aux-native` | Yes | Yes | No |
| Host library, CLI, agent | Yes | Yes | The existing `DRIVELINK_TSAN` build |

- The undefined-behaviour build of `native` needs no code change: all 11 programs pass
  with GCC 15 on Linux, without a report.
- The IMU stall sweep alone takes 141 s with it, so the native cases run in parallel
  parts.
- A failure opens or updates one tracking issue, as the red `main` issue does
  (ci_gate/D-11), and closes it when the run passes. Results are never retried
  (ci_gate/D-7).
- Address and thread runs are not measured. Q3 fixes what they find, or agrees a
  follow-up with the user when a finding is a product bug.

## 5. Firmware layers (Q4)

`tools/layers.py` reads one table and the sources. It needs no compiler and takes
seconds. The check is `layers`, in `quick` and on every pull request that touches
firmware, aux, `protocol/`, `hwcaps/` or the table (D-15).

| Layer | Holds |
|---|---|
| 7 | Aux runtime with its adapters; every target, main and aux |
| 6 | `platforms/esp_idf/*`, `platforms/stm32/*` |
| 5 | `mod_*`, `module_catalog` |
| 4 | `core` |
| 3 | `link`, `diag`, `pin_drive`, `bus_master`, `i2c_sim` |
| 2 | `rtos_util`, then `core_os` |
| 1 | `protocol`, `hwcaps`, `pid`, `cascade`, `velocity_estimator`, `imu_fusion`, `fw_update`, the aux `common` and `bootloader` |

### Rules

1. **Downward only.** A component includes and links lower layers (D-9).
2. **Everything is assigned** (D-11). The check finds components by folder: each one
   under `firmware/components/`, `firmware/platforms/<platform>/`, `firmware/targets/`
   and `aux_controller/`, and the two shared libraries. A folder without a row fails,
   and so does a row without a folder.
3. **Same-layer dependencies are listed** (D-12), each with `from`, `to`, the headers it
   covers and a reason. An entry allows one direction only. One that no include uses
   fails, so the list can't go stale.
4. **No cycles** (D-13). The check builds the graph from every real dependency, exceptions
   included, and refuses any cycle.
5. **Platforms are separate** (D-14). Code in one platform folder never includes or links
   another's. The rule compares folder names, so a third platform is covered from its
   first file, and no exception can be written for it. The same holds between targets
   and between the aux runtime's adapters. A target uses one platform.
6. **Shared code stays free of platforms.** Layers 1 to 5 and the shared part of the aux
   runtime include no ESP-IDF, HAL or CMSIS header. FreeRTOS headers are allowed only
   in a component's `backend/freertos/`, in platforms, targets and the aux runtime.
7. **Headers with several providers are named.** Some headers are supplied once per
   platform, target or backend, such as `core_link_platform_config.hpp`,
   `diag_platform_config.hpp`, `task_timer.hpp` and `rtos_backend.hpp`. The table lists
   each with its owner and providers. Any other header name found in two components
   fails, so an include never resolves by guess.
8. **CMake counts too.** `REQUIRES`, `target_link_libraries` and paths into another
   component's folder are dependencies as an include is. A component's own ESP-IDF
   backend in `platforms/esp_idf/` is part of its build and is declared as that.

Tests, simulators in `host/vdev/` and `fixture/` are not in the graph.

### The cycles to remove

`core_os`, `diag`, `link` and `rtos_util` form one cycle today. It lies in backends and
build files; no public interface has to change.

| Dependency to remove | Change |
|---|---|
| `core_os` on `diag`: `diag_sink_freertos.cpp`, and the native sink in `core_os_native.cpp` | `diag` implements `core_os`'s sink interface, in its own FreeRTOS and native backends |
| `core_os` on `rtos_util`: the backends hold the code behind `rtos_util`'s headers | The synchronisation and task files move to backends of `rtos_util` |
| `rtos_util` on `core_os`: its ESP-IDF build compiles `core_os`'s `clock.cpp` | The clock is built by `core_os` alone |

`link` and `diag` then depend on `core_os` and `rtos_util`, and `diag` on `link` by
exception. `core` includes a configuration header that a platform or target supplies,
which rule 7 names.

### First exceptions

Read from today's includes; Q4 settles the final list with its reasons.

| Layer | From → to |
|---|---|
| 5 | `mod_imu_i2c` → `mod_bus`; `mod_aux_link` → `mod_bus`, `mod_motor`, `mod_servo`; `mod_mock` → `mod_motor`; `module_catalog` → each module |
| 3 | `diag` → `link` |
| 2 | `core_os` → `rtos_util` |
| 1 | `cascade` → `pid`; `fw_update` → `protocol`; aux `common` → `protocol`, `hwcaps`, `cascade`, `velocity_estimator`; aux `bootloader` → `common`, `fw_update`, `protocol` |
| 6 | Within one platform, such as `stm32/tim` → `stm32/gpio` |
| 7 | An aux target → the aux runtime and its own adapter |

### Banned calls

The same tool checks the prose rules that a text search can decide. Each rule names
where it applies, the replacement and the document.

| Rule | Where |
|---|---|
| No bare FreeRTOS task create or delete; use `rtos_util` | Everywhere but the task backends |
| No `ESP_ERROR_CHECK` | All firmware |
| No `ESP_LOG*` or `LINK_LOG*` | Main firmware |
| `core_os::lockFreeAtomic<T>()`, not `is_always_lock_free` | Main firmware |
| `msToTicksCeil`, not `pdMS_TO_TICKS`, for small or configurable delays | All firmware |

Known deviations to fix: the F411 console's `xTaskCreate`, two uses of
`is_always_lock_free`, and those of the 19 `pdMS_TO_TICKS` lines that round a short or
configurable delay down.

## 6. clang-tidy (Q5a, Q5b, Q7)

- **Profile:** 15 to 20 named checks, not whole groups. Candidates that found something
  worth fixing: uninitialised members and invalid enum defaults, unchecked optionals,
  loop variables that are too small, wrong rounding, empty catches, unused results of
  the standard library, throwing static initialisers, and the path analyser. Left out as
  noise here: assignment in a condition, integer to pointer (registers), padding.
- **Where:** product code in the native firmware, aux and host builds (D-16). Shared code
  is analysed once, on Linux. Arm- and Xtensa-only drivers are not covered; Q5a tries the
  Arm build and tells the user what it would add.
- **Measured** with a wider profile: about 106 findings in 146 firmware files (70 s on 12
  threads), 13 in 45 aux files, 82 in 39 host files, 39 in a third of the GUI. None is a
  confirmed live bug.
- **On a pull request** it analyses the files the change affects, headers included, and
  everything when the profile or the build changes. The aim is four minutes. Nightly it
  analyses everything.
- **cppcheck** runs once while Q5a is planned (D-24). Its real finding is in
  `fw_update/src/engine.cpp`: `copyStoreToApp` divides by the program unit before it
  checks it for zero. Both flash drivers return a constant, so it can't happen today;
  Q5a moves the check up.
- **Complexity** is reported from Q5a on. The limit of 75 (D-5) blocks an area once its
  splits have merged. 19 functions are above it, with two thirds of the GUI unmeasured:

| Phase | Functions |
|---|---|
| Q7a | CLI `run` (536), `main` (145), `parseArguments` (91); GUI `main` (444), `otaView` (93) |
| Q7b | `compatible` (204), `makeOperations` (185), `checkRootBounds` (175), `allocateConfig` (144), `candidates` (133), `validateFixedFields` (103), `fillParams` (95), `dynamicBoundsOk` (91), `otaUpload` (90), `receive` (78) |
| Q7c | `dispatch` (340), `validateLayout` (145), `boot` (79); `hwcaps` `resolveFixedAfGroup` (114) |

## 7. Lint, CodeQL and QML (Q1, Q6a)

- **`lint`:** ruff, shellcheck, actionlint and zizmor. ruff uses its error and bug rules
  (`F`, `E9`, `B`), not style; that is about 200 findings in 268 files. shellcheck and
  actionlint report next to nothing. zizmor's open findings are fixed or suppressed with
  a reason.
- **A bare `NOLINT`,** or one without a reason, fails `lint` (D-3), as do the same markers
  of the other tools.
- **CodeQL:** Python, JavaScript and workflows on pull requests, C++ weekly without a
  build.
- **qmllint:** the GUI's style module, with Qt's generated target; about 60 findings.

## 8. Trend (Q6b)

After each `main` build, a script reads flash, static RAM and the largest frames of each
image from its ELF, map and `-fstack-usage` files. A nightly job writes them to one
tracking issue, with a mark where a value grew by more than a set step. The limits that
fail a build stay as they are.

## 9. Tools not used

| Tool | Why |
|---|---|
| GCC `-fanalyzer` | 12 findings in 146 files; those read were false or rested on a caller's contract. [GCC 14's notes](https://gcc.gnu.org/gcc-14/changes.html) call it suitable only for C |
| cppcheck as a check | See D-24 |
| MISRA suites | [MISRA C++:2023 targets C++17](https://www.mathworks.com/help/bugfinder/misra-cpp-2023-rules-and-directives.html); this code is C++20 and C++23, and no certification is planned |
| PVS-Studio | Overlaps clang-tidy, and its [free licence](https://pvs-studio.com/en/order/open-source-license/) requires mentions in the README, commits and PRs |
| SonarQube Cloud | A second dashboard and gate beside `CI passed` |
| mypy, pyright | 579 of 4,755 Python functions are annotated. Later, starting with `tools/validation/` |

## 10. Adding a microcontroller

A new target adds its rows to the layer table and links the shared warning and frame
helper. The platform rule, the banned calls and the analysis of shared code apply
without a change. No check has code for one microcontroller.
[docs/adding-a-target.md](../../docs/adding-a-target.md) gets these steps in Q2b and Q4.
