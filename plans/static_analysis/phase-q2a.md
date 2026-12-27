# Q2a — One warning policy

The plan for phase Q2a of [Static analysis](roadmap.md#q2a--one-warning-policy), agreed on
2026-12-25. Progress, results and the handoff are in the PR description. It implements
design §3 without the frame limit, with D-2, D-3, D-16, D-18, D-25 and D-32 to D-35.

**Goal:** every first-party C++ target, tests included, gets its warnings from one CMake
helper, and dropping a firmware result is a compile error. The firmware behaves as before.

**Not in scope:** the stack-frame limit (Q2b), clang-tidy, `-Wsign-conversion`, formatting,
any change to the wire, timing or a safety rule.

**Size:** about 1,000 to 1,400 lines, most of them one-line edits.

## Who does what

| Part | Where | What |
|---|---|---|
| 1 | A cloud session | Steps 1 to 7: all code, fixes, docs, and the comparison of the Arm images |
| 2 | The bench PC, with `/bench-run <pr>` | B0 and B1: the comparison of the ESP32-S3 images, and a bench run if it is needed |

## Starting (Part 1)

- The plan commit is on branch `static_analysis-phase-q2a`, which has its draft PR. Continue
  on both. Merge `origin/main` first if it has moved.
- Read [docs/cloud.md](../../docs/cloud.md), [workflow.md](workflow.md), design §1 to §3, and
  each `CLAUDE.md` on the path of a file before editing it.
- Q1 ([PR 473](https://github.com/drivelinkorg/drivelink_v2/pull/473)) adds D-28 to D-31 and
  the `lint` check. If it merges first, take it in and keep both sets of rows. Q4 also edits
  the firmware's CMake files: if it is open, ask the user about the order.

## What was measured

On the PC at `ba218b8a`, in a scratch copy without `-Werror` and the `-Wno-` flags, with the
flags of design §3: GCC 16.2 (native), 13.1 (Windows host and GUI), 15.2 (Linux host, agent,
ROS Lyrical), Arm GCC 14.3 and ESP-IDF 5.5.2's Xtensa GCC. 147 findings in 67 files:

| Area | Findings |
|---|---|
| `firmware/components`, `firmware/platforms` | 32 |
| `firmware/test`, `aux_controller/test`, `hwcaps/test`, `fixture/test` | 52 |
| `aux_controller/targets/esp32s3` | 1 |
| `host/libdrivelink`, `config_yaml`, `vdev`, `agent`, `ros` | 29 |
| `host/gui` | 25, of which 13 in its tests |
| `host/test` | 8 |

| Warning | Findings |
|---|---|
| `-Wconversion` | 59 |
| `-Wshadow` | 44 |
| `unused-result` (D-32) | 23 |
| `-Wdouble-promotion` | 18 |
| `-Wsign-compare` | 3 |
| `-Wunused-parameter` | 0 |

- None of those read is a real bug.
- The F411 images, both bootloaders and the fixture firmware have no finding.
- ROS Jazzy, `arm64` and the bench images of the H723 and F411 weren't measured. CI shows
  them.
- **ESP-IDF's own components don't pass these flags.** The helper goes on our components one
  by one, never on the whole project.
- **One ESP-IDF header warns inside our code:** `hal/i2c_ll.h`, included by the S3 aux's
  `i2c_slave.cpp`, gives 54 warnings. A wrapper header with `#pragma GCC system_header` that
  includes it removes them and still reports our own code. Tried on the Xtensa compiler.
- `fw_update::Result`, which design §3 named, is a value stored in the journal. The result
  of a call there is `fw_update::UpdateStatus`.

### Findings a cloud session can't reproduce

| Place | Finding |
|---|---|
| `aux_controller/targets/esp32s3/main/i2c_slave.cpp:195` | `int` compared with `SOC_I2C_NUM` |
| `firmware/platforms/esp_idf/core_os/src/ota_idf.cpp:54`, `:55` | `int` to `uint8_t` |
| `firmware/platforms/esp_idf/rotary_encoder_hal/src/encoder.cpp:45`, `:54`, `:66` | `PcntPool::deallocate()` dropped |
| `firmware/test/uart_comm/main/test_uart_comm_main.cpp:142`, `:165`, `:181`, `:205`, `:215`, `:224`, `:226`, `:234`, `:256` | `link::Result` dropped |
| `host/ros/drivelink_hardware/test/test_integration.cpp:965`, `:1182`; `test_mapping.cpp:1259` | `float` to `double`; `info` shadowed; `int` to `uint16_t` |

## Part 1 — cloud session

Commit at the end of each step. Push at the end of a step or when stopping. The new flags
are switched on in the last commit of step 5, so that CI is green after every push.

1. **`tools/compare_code.py`** (D-34), standard library only. It compares the object files of
   two build folders, so that a moved address doesn't show.
   - It pairs the object files by their path in the build folder and compares, per function,
     the disassembly with its relocations (`objdump -dr`), and the contents of the read-only
     and data sections. Debug information is left out.
   - It prints each function or section that differs, is new or is gone, with its object file,
     and exits with 1 if there is one. `--diff NAME` shows both versions. An object file that
     it can't read, or a folder without any, is an error and not "equal".
   - It works for Arm and Xtensa. The `objdump` comes from the option or from
     `tools/validation/workspace.py`.
   - Tests in `tools/tests/test_compare_code.py` with canned `objdump` output: equal code at
     other addresses, a changed instruction, a changed call target, changed data, a new and a
     missing function, an unreadable file, an empty folder.
2. **`cmake/DriveLinkWarnings.cmake`** (D-35), with one function,
   `drivelink_warnings(<target> [extra flags...])`. In this step it holds today's
   `-Wall -Wextra -Werror`, and the two `-Wno-` flags where they are now.
   - Every first-party target that compiles sources calls it: firmware, aux, `protocol`,
     `hwcaps`, fixture, host, GUI, vdev, agent, ROS and all tests. The copies in the CMake
     files go, with `add_compile_options` in the superbuild and the loops in `native.cmake`,
     the H723 target and the native tests.
   - The flags apply to C++. A target that also compiles vendored C (`imu_fusion`, `lfs_kv`)
     keeps today's flags for the C files.
   - Under ESP-IDF it is called with `${COMPONENT_LIB}` after `idf_component_register`, and
     leaves header-only components alone. ESP-IDF also runs each component's CMake file as a
     script to collect the requirements: the include must work there.
   - ROS keeps `-Wpedantic`, and `hwcaps` keeps `-pedantic-errors` in the aux tests, as extras.
     The F411 bootloaders keep their `-Wstack-usage` until Q2b.
   - **Who needs the file:** `tools/package_ros.py` stages only `DriveLinkVersion.cmake`, and
     several checks in `tools/validation/checks.py` name only that file as an input. Search
     for `DriveLinkVersion.cmake` in `tools/` and `.github/`.
   - Tests: `test_package_ros.py` for the staged file, and that a change to the helper selects
     every check that compiles C++.
3. **Findings in firmware and shared code** (`firmware/`, `aux_controller/`, `protocol/`,
   `hwcaps/`, `fixture/`, tests included). Build with the new flags in a local edit of the
   helper that isn't committed.
   - An explicit conversion where the range is known, a better type where that is simpler, a
     new name for a shadowing variable. No arithmetic changes: a `float` that is widened today
     is widened by a cast.
   - The wrapper header for `hal/i2c_ll.h`, in the S3 aux target.
   - A finding that shows a real bug: tell the user before changing behaviour.
   - Tests: the native or aux-native cases nearest to each changed file.
4. **Findings in the host** (library, `config_yaml`, vdev, agent, CLI, GUI, ROS and their
   tests), in the same way. `drivelink::Error` is public: rename the constructor's
   parameters, not the members. Tests: `dev.py host test "<filter>"` nearest to each file.
5. **`[[nodiscard]]`** (D-32, D-33), then the flags.
   - On the types `core::Status`, `link::Result`, `fw_update::UpdateStatus`,
     `stm32_nor::Result`, `KvInitResult`, `lfs_kv`'s `InitResult`, `mod_bus::ExchangeStatus`,
     `mod_imu_i2c::ReadOutcome`, the clock plan results, `aux_common::BoardError`, the aux
     link's result enums in `protocol`, `hwcaps::CheckResult` and the fixture's `FeedResult`.
   - On every function declared in a first-party header that returns `core_os::Err` or
     `esp_err_t`: 144 today, overrides included.
   - Host: only results that report a failure by value (`ConfigVerifyResult`,
     `ConfigApplyResult`, `AllocationResult`, `LinkTrialResult`, `OtaUpdateResult`). Not what a
     `Client` call returns (`SystemResult`, `OperationResult`, `LayoutResult`, `ParamResult`,
     `ActionResult`, `AuxUpdateStatus`): `Client` throws when the device refuses.
   - An intended discard is `(void)`. Before each, check that the error can be ignored there.
     Where it can't, tell the user.
   - The last commit of this step puts the flags of design §3 into the helper and removes the
     two `-Wno-` flags. Push it and read every compile job.
6. **The guard,** `tools/tests/test_cmake_warnings.py`. It reads the tracked first-party files
   and fails with file and line on:
   - a target that compiles sources without `drivelink_warnings()`, or an ESP-IDF component
     without it. Vendored targets are listed by name with a reason;
   - a warning flag in a CMake file other than the helper, apart from the listed extras;
   - a function in a first-party header that returns `Err` or `esp_err_t` without
     `[[nodiscard]]`.

   Each rule gets a sample that fails. The `tools` check must run when a CMake file or a
   firmware header changes: add what is missing to its inputs.
7. **Compare and finish.**
   - Build the base (`git merge-base origin/main HEAD`) and the branch **in the same folder**,
     one after the other, because images embed source paths (issue 429). Keep the first build's
     object files elsewhere. Compare every H723 and F411 image that `fw-h723` and `aux-f411`
     build, and the fixture. If `objdump` for Arm can't be run in the cloud session, leave this
     to B0 and say so in the PR.
   - The PR lists each function that differs, with the reason. A cast, a rename, `(void)` and
     `[[nodiscard]]` give the same code, so each difference needs a look. A change in line
     numbers may show where `__LINE__` or an assertion is used.
   - A difference in boot, update or safety code goes to B1. Any other goes into a
     [hardware checklist](../hardware-checklist.md) row that names Q8, with pass criteria.
   - Docs: `docs/adding-a-target.md`, `docs/adding-a-module.md` (the helper and
     `[[nodiscard]]`), `docs/development.md` (the helper and `compare_code.py`),
     `firmware/platforms/stm32/README.md`, `hwcaps/README.md`, `firmware/components/CLAUDE.md`
     (one line on `[[nodiscard]]` for `Err`). Notes under Q4, Q5a and Q7c in the roadmap on
     how to use `compare_code.py`.
   - `quick`, the push, then the label `ci:full`: the flags also compile on `arm64`, and it
     runs the Windows, ROS and package jobs on the draft. Fix what they find.
   - The Validation section with the image sizes before and after and the CI time, and the
     `Feedback:` line. The PR stays a draft for Part 2.

**Stop and ask the user** when a finding shows a real bug, when CI shows more than about 100
findings beyond the 147, or when the same CI job still fails after two attempts.

## Part 2 — the bench PC

Run with `/bench-run <pr>` in a session on the PC.

- **B0. ESP32-S3 code.** No board needed. In one folder, build the base and then the branch,
  and compare them with `tools/compare_code.py`: the main firmware (generic image), the aux
  images (SPI and I2C) and the HIL app. Also the Arm images, if step 7 left them here.
  **Pass:** each difference is listed in the PR with its reason, as in step 7.
- **B1. Bench, only if needed.** If boot, update or safety code differs on a target, run its
  check here (D-18):
  - ESP32-S3: OTA with confirm and rollback, and the bare suite;
  - STM32H723: loader, update and rollback, and the bare suite.

  The code to look at: `ota_idf.cpp`, `command_service.cpp` (the update status),
  `core_link.cpp` and `aux_controller.cpp`. With no difference there, B1 is recorded as not
  needed.

Then the PR is marked ready.

## Gate

- `ci:full`, on `amd64` and `arm64`.
- The comparison of all images (step 7 and B0), and B1 if it applies.

## Exit criteria

- Every first-party C++ target gets its warnings from the helper, which holds the flags of
  design §3. No `-Wno-sign-compare` or `-Wno-unused-parameter` is left.
- No warning is suppressed, apart from the wrapper of the one ESP-IDF header.
- A dropped firmware result doesn't compile, and the guard keeps it so for new functions.
- Every function whose machine code changed is listed and explained.
