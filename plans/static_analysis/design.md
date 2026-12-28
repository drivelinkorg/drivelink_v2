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
| Results | `[[nodiscard]]` on one function | `core::Status`, `link::Result` and the update results can be dropped silently |
| C++ analysis | None | clang-tidy, complexity |
| Sanitizers | Until Q3, a ThreadSanitizer build of the host tests, run by hand | Address and undefined behaviour; any of them in CI |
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
| Nightly | Sanitizers; the size and stack trend | No. A sanitizer failure opens a tracking issue |
| Weekly | CodeQL for C++ | No. A finding opens a tracking issue and goes to code scanning (D-52, D-53) |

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
  through `tools/validation/workspace.py`, and reported by `doctor.py`. The lint tools
  come from pip and need no CI image (D-30).

## 3. Compiler policy (Q2a, Q2b)

One CMake helper holds the flags of all first-party C++: firmware, aux, the shared
libraries, host, fixture and tests. It replaces the copies in the CMake files. Vendor
code keeps its own flags.

- **Warnings:** `-Wall -Wextra -Werror -Wconversion -Wshadow -Wdouble-promotion
  -Wsign-compare -Wunused-parameter`. The last two by name, since ESP-IDF switches them off.
  `-Wno-sign-compare` and `-Wno-unused-parameter` go: our code has no unused parameter.
- **Per target** (D-35). Under ESP-IDF the helper is called for each of our components, since
  ESP-IDF's own don't pass these flags. A test keeps every target on the helper.
- **Measured** for [Q2a](phase-q2a.md#what-was-measured) on every compiler, tests included:
  147 findings in 67 files, `[[nodiscard]]` included.
- **`[[nodiscard]]`** (D-32) on `core::Status`, `link::Result`, `fw_update::UpdateStatus`,
  `stm32_nor::Result` and other first-party result types, and on every function that returns
  `core_os::Err` or `esp_err_t`. Not on what a host `Client` call returns (D-33). An intended
  discard is
  `(void)`. It is no suppression in the sense of D-3 and needs a comment only where the
  reason isn't plain.
- **Frames:** `-Wstack-usage=1024` (D-8) on every build that isn't for a desktop operating
  system (D-47): the S3, S3 aux, H723 app and loader, F411 app and bootloaders, and the
  fixture. The bootloaders' own larger limit goes.

Eight functions were over the limit ([Q2b](phase-q2b.md#what-was-measured) measured every
image):

| Function | Bytes |
|---|---|
| `main` of the F411 bootloaders | 18,152 |
| `checkLayout` in `hwcaps/src/checker.cpp` | 2,368 |
| `encodeEntriesPage` in the diag reporter | 1,888 |
| `sendCounterDeltas` in the diag reporter | 1,520 |
| `runBoot` in `fw_update` | 1,400 |
| `decodeReply` in the aux link codec | 1,152 |
| `decodeState` in the aux link codec | 1,136 |
| `buildCyclicReply` in the aux link slave | 1,136 |

A frame shrinks by passing a buffer in, by using storage the owner already has, or by keeping
steps that would be inlined functions of their own.
Moving a buffer to `static` needs a look at reentrancy. The limit is per function; the
sum over a call chain stays with the bench's stack marks.

## 4. Sanitizers (Q3)

A nightly workflow, run by hand too ([how to run it](../../docs/development.md#sanitizers-githubworkflowssanitizersyml)).
Address and undefined behaviour share one build (D-41):

| Suite | Undefined behaviour | Address | Thread |
|---|---|---|---|
| `native`, `aux-native` | Yes | Yes | No |
| Host library, CLI, agent | Yes | Yes | The host unit and concurrency tests only |

- **Measured** with GCC 15.2 at `-O1` on 16 threads: `native` and `aux-native` about 1 min, the
  host and agent tests about 5 min, the thread build's tests under 2 min. The IMU stall sweep
  takes 44 s of the first, so CTest runs the native parts beside each other.
- **A control** runs before the tests, with one planted bug of each kind. It found that with
  GCC's shared runtimes the undefined-behaviour reports of a process went to its stderr, not to
  the report files, and a test that starts a vdev can drop them. The build links both runtimes
  statically.
- **Warnings** don't fail these builds (D-42).
- **False reports** of the thread sanitizer are suppressed by function, in one file (D-69).
- A failure opens or updates one tracking issue, as the red `main` issue does
  (ci_gate/D-11), and closes it when the run passes. Results are never retried
  (ci_gate/D-7).

## 5. Firmware layers (Q4)

`tools/layers.py` reads one table and the sources. It needs no compiler and takes
seconds. The check is `layers`, in `quick` and on every pull request that touches
firmware, aux, `protocol/`, `hwcaps/`, `cmake/`, the table, the tool or its tests (D-15).

| Layer | Holds |
|---|---|
| 7 | Aux runtime with its adapters; every target, main and aux |
| 6 | `platforms/esp_idf/*`, `platforms/stm32/*` |
| 5 | `mod_*`, `module_catalog` |
| 4 | `core` |
| 3 | `link`, `diag`, `pin_drive`, `bus_master`, `i2c_sim` |
| 2 | `rtos_util`, then the new `os_base`, then `core_os` |
| 1 | `protocol`, `hwcaps`, `pid`, `cascade`, `velocity_estimator`, `imu_fusion`, `fw_update`, the aux `common` and `bootloader` |

### Rules

1. **Downward only.** A component includes and links lower layers (D-9).
2. **Everything is assigned** (D-11). Every folder under `firmware/`, `firmware/components/`,
   `firmware/platforms/<platform>/`, `firmware/targets/` and `aux_controller/`, and the
   two shared libraries, has a row of one of three kinds: a component with its layer,
   the backend of a named component, or "not a component" with a reason (such as
   `stm32/cmake` and `aux_controller/test`). A folder without a row fails, and so does a
   row without a folder. Where one folder serves two components, as
   `stm32/core_os` does, the row lists the files of each.
3. **Same-layer dependencies are listed** (D-12), one entry per pair: `from`, `to`, the
   headers it covers and a reason. An entry allows one direction and those headers only.
   An entry without a reason fails, and so does one that no include uses.
4. **No cycles** (D-13). The check builds the graph from every real dependency, exceptions
   included, and refuses any cycle. A backend in a platform folder ranks as layer 6, because
   it uses that platform's drivers, but counts with its component when the check looks for
   cycles (D-37). It uses no component above its own component's layer (D-40).
5. **Platforms are separate** (D-14). Code in one platform folder never includes or links
   another's. The rule compares folder names, so a third platform is covered from its
   first file. The table refuses an exception for it. The same holds between targets
   and between the aux runtime's adapters. A target uses one platform.
6. **Shared code stays free of platforms.** Layers 1 to 5 and the shared part of the aux
   runtime include no ESP-IDF, HAL or CMSIS header. FreeRTOS headers are allowed only
   in a component's `backend/freertos/`, in platforms, targets and the aux runtime.
7. **Supplied headers are named.** Some headers belong to one component and are supplied
   by a platform, a target or a backend. The table lists each with its owner and its
   providers. The owner gets no dependency on a provider; a provider depends on the owner
   as usual. Today: `core_link_platform_config.hpp`, `diag_platform_config.hpp`,
   `task_timer.hpp`, `rtos_backend.hpp`, `core_os/detail/backend_types.hpp`,
   `port_impl.hpp`, `stm32_device.h`, `usb_identity.h`, and two that the H723 target
   supplies to `stm32/core_os`: `nor_bus.hpp` and the generated `target/memory_map.hpp`.
8. **Every include resolves.** One that matches no file, or files in two components, fails
   unless the table names it as a supplied, generated, SDK or vendor header. The FreeRTOS
   wrappers in `stm32/core_os/include/freertos/` count as SDK headers: ESP-IDF brings its
   own under the same names, so including one is no dependency on the STM32 platform.
9. **CMake counts too.** `REQUIRES`, `target_link_libraries` and paths into another
   component's folder are dependencies as an include is. A target that a platform
   function defines, such as `drivelink_stm32_rtos_util_library()`, has a row that names
   its component, and may compile only that component's files. So does a target that a
   file defines for another component, as the STM32 targets' `drivelink_core_os`. A CMake
   command, property or variable that the tool doesn't know fails.

Tests, simulators in `host/vdev/` and `fixture/` are not in the graph.

### The cycles to remove

`core_os`, `diag`, `link` and `rtos_util` form one cycle today, in backends and build
files. The interfaces that device code uses keep their names and include paths.

A new component, `os_base`, sits in layer 2 between `rtos_util` and `core_os` (D-26). It
holds the clock, mutex, event and `TaskTimer`, which on STM32 need `rtos_util`'s tasks.
It also holds what those need: `core_os/types.hpp`, the state of the mutex and event in a
header of their own, and the real-time guard that the native ones report to (D-36).
Every image can link it. The aux S3 image gets its clock only through `rtos_util` today
and can't link `core_os`, which brings OTA, NVS and PSRAM.

| Dependency to remove | Change |
|---|---|
| `core_os` on `diag`: the sinks in `diag_sink_freertos.cpp` and `core_os_native.cpp` | `diag` implements `core_os`'s sink interface in its own FreeRTOS and native backends, with the test header `native_diag.hpp`. `core_os` still calls the interface, so a native program that links `core_os` links `diag` too |
| `core_os` on `diag`, ESP-IDF: `ota_idf.cpp` uses `errorCategory()`; `core_os_idf.cpp` includes `diag.hpp` without using it | The mapping from `esp_err_t` moves to `core_os`'s ESP-IDF backend, where `diag` uses it. The unused include and `PRIV_REQUIRES diag` go |
| `core_os` on `rtos_util`: `rtos_sync.cpp`, `stoppable_task.cpp`, `rtos_native.cpp` and their headers lie in `core_os`'s backends | They move to backends of `rtos_util` |
| `rtos_util` on `core_os`, ESP-IDF: it compiles `clock.cpp` | `clock.cpp` and `task_timer.cpp` go to `os_base` |
| `rtos_util` on `core_os`, STM32: `drivelink_stm32_rtos_util_library()` compiles `sync.cpp`, `clock.cpp`, `timer_service.cpp` and `task_timer.cpp`, and exports `core_os/include` | These go to a library for `os_base`. `rtos_util` keeps `task_platform.cpp`, without its use of `core_os/types.hpp` |

`link` and `diag` then depend on layer 2 only, and `diag` on `link` by exception.

### First exceptions

Read from today's includes and CMake files; Q4 settles the final list with its reasons.

| Layer | From → to |
|---|---|
| 7 | An aux target → the aux runtime and its own adapter; an adapter → the aux runtime |
| 6 | Pairs within one platform, such as `stm32/tim` → `stm32/gpio`: 8 on ESP-IDF and 22 on STM32, each with its own entry. The eighth, `esp_idf/diag` → `esp_idf/core_os`, comes from the move of the `esp_err_t` mapping above |
| 5 | `mod_imu_i2c` → `mod_bus`; `mod_aux_link` → `mod_bus`, `mod_motor`, `mod_servo`; `mod_mock` → `mod_motor`; `module_catalog` → each module |
| 3 | `diag` → `link` |
| 2 | `os_base` → `rtos_util`; `core_os` → `os_base`, `rtos_util` |
| 1 | `cascade` → `pid`; `fw_update` → `protocol`; aux `common` → `protocol`, `hwcaps`, `cascade`, `pid`, `velocity_estimator`; aux `bootloader` → `common`, `fw_update`, `protocol` |

### Banned calls

The same tool checks the prose rules that a text search can decide. Each rule names
where it applies, the replacement and the document.

| Rule | Where |
|---|---|
| No bare FreeRTOS task create or delete; use `rtos_util` | Everywhere but the task backends |
| No `ESP_ERROR_CHECK` | All firmware |
| No `ESP_LOG*` or `LINK_LOG*` | Main firmware |
| `core_os::lockFreeAtomic<T>()`, not `is_always_lock_free` | Main firmware |
| `msToTicksCeil`, not `pdMS_TO_TICKS` (D-38) | All firmware |

Known deviations to fix: the F411 console's `xTaskCreate`, two uses of
`is_always_lock_free`, and every `pdMS_TO_TICKS`.

## 6. clang-tidy (Q5a, Q5b, Q7)

- **Profile:** the path analyser and about 20 named rules, not whole groups
  ([list](phase-q5a.md#the-profile), D-55): uninitialised members and variables, invalid enum
  defaults, unchecked optionals, loop variables that are too small, widened multiplications,
  wrong rounding, empty catches and unused results of the standard library. Left out as
  noise here: assignment in a condition, integer to pointer and fixed addresses (registers),
  padding, static initialisers.
- **Where:** product code in the native firmware, aux and host builds (D-16), and in the
  H723 and F411 builds (D-57). A file is analysed once. The 34 files that need ESP-IDF
  aren't covered. Q5b adds every product file under `host/`, the ROS packages included (D-64).
- **Measured** with a wider profile: about 106 findings in 146 firmware files (70 s on 12
  threads) and 13 in 45 aux files. The host has 167 with the profile, in 95 files
  ([Q5b](phase-q5b.md#what-was-measured)). One was a bug, fixed there: discovery took
  the label of a malformed service name.
- **On a pull request** that changes a file it reads, it analyses everything (D-56). The aim
  is four minutes for each job. The host gets one of its own, which may take ten (D-63), and
  ROS another.
- **The program** is a pinned download (D-58).
- **cppcheck** ran once while Q5a was planned (D-24). Its real finding is in
  `fw_update/src/engine.cpp`: `copyStoreToApp` divides by the program unit before it
  checks it for zero. Both flash drivers return a constant, so it can't happen today;
  Q7c moves the check up (D-59).
- **Complexity** is reported from Q5a on. The limit of 75 (D-5) blocks everywhere but in the
  folders that `NOT_SPLIT_YET` in `tools/tidy.py` lists, and each phase removes its own (D-67). Code
  inside macros doesn't count (D-73): the logging macros of rclcpp alone put nine functions of the ROS
  packages above the limit. The functions above it, of which those of Q7a, Q7b, Q7d and Q7e are split
  (the numbers are from before D-73, which lowers a few of them by 2):

| Phase | Functions |
|---|---|
| Q7a | CLI `run` (536), `main` (145), `parseArguments` (91); vdev `scenario` (108), `tick` (95) |
| Q7b | `compatible` (204), `makeOperations` (185), `checkRootBounds` (175), `allocateConfig` (144), `candidates` (133), `validateFixedFields` (103), `fillParams` (95), `dynamicBoundsOk` (91), `otaUpload` (90), `receive` (80) |
| Q7c | `dispatch` (340), `validateLayout` (145), `boot` (79); `hwcaps` `resolveFixedAfGroup` (114) |
| Q7d | Mapping of the ROS plugin `resolve` (116). With macros counted (D-65) also the plugin's `prepare_command_mode_switch` (632), `on_activate` (409), `on_error` (247), `armDevice` (210), `on_configure` (180), `release` (163), `on_deactivate` (116) and `workerLoop` (98), and the bringup's `tick` (78): without them at most 53, so not split |
| Q7e | GUI `main` (459), `open` (123) with a lambda (79), `refresh` (116), `syncMonitor` (102), `setupLoopStats` (98), `finishClose` (95), `otaView` (93), `sendParam` (85), `runOp` (83), `reset` of the layout model (81) |

## 7. Lint, CodeQL and QML (Q1, Q6a)

- **`lint`:** ruff, shellcheck, actionlint and zizmor. ruff uses its error and bug rules
  (`F`, `E9`, `B`), not style, and `RUF100`, which finds markers that suppress nothing
  (D-28); that is about 300 findings in 268 files. shellcheck and
  actionlint report next to nothing. zizmor runs offline, without its `self-repository`
  rule (D-29), and its results are handled under the
  [feedback rules](../../docs/agent-workflow.md#feedback).
- **A bare `NOLINT`,** or one without a reason, fails `lint` (D-3), as do the same markers
  of the other tools (D-31).
- **CodeQL:** Python, JavaScript and workflows on pull requests, C++ weekly without a
  build. The extended security rules (D-49), in a check of our own from a pinned download
  (D-50, D-51), with suppressions in the source (D-54).
- **qmllint:** the GUI's style module, with Qt's generated target in `host-linux`, where
  one warning fails it. The rest of the GUI is out of scope (D-1).

## 8. Trend (Q6b)

A nightly workflow, `size-trend.yml`, builds the 12 images of `main` (D-60). `tools/size_trend.py`
reads the flash, static RAM and largest frames of each from its `.bin`, ELF, map and `-fstack-usage`
files and writes them to one tracking issue that stays open and holds the history. A value that
grew by more than a set share of its limit gets a mark (D-61) and a comment (D-62). The limits
that fail a build stay as they are.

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
