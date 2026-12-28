# Q7c — Splits in the firmware and `hwcaps`

The plan for phase Q7c of [Static analysis](roadmap.md#q7c--splits-in-the-firmware-and-hwcaps), agreed on
2026-12-28. Progress, results and the handoff are in the PR description. It implements design §6, with
D-2, D-4, D-5, D-18, D-34, D-59, D-67 and D-70 to D-72.

**Goal:** no function of `firmware/`, `aux_controller/`, `protocol/` and `hwcaps/` is above the complexity
limit of 75, and the limit then blocks there.

**Not in scope:** any change to the wire, to the order of commands, checks or start-up steps, or to a result,
detail or diagnostic code. A real bug that shows up is raised with the user, not fixed silently.

**Size:** about 1,500 to 2,000 lines, mostly moved. Difficulty 6, importance 8.

**Where:** Part 1 in a cloud session, Part 2 on the bench PC.

## What was measured

At `1389a10c`, with clang-tidy 22.1.8 and a gcov run of the native tests on Windows,
all 1,020 but nine slow flash and IMU cases:

| Function | Complexity | Lines that no native test ran |
|---|---|---|
| `CommandService::dispatch` | 340 | 66 of 234: BENCH_STALL, the task statistics, the crash record, an accepted BENCH_CRASH, SAVE, DISARM and REVERT over the wire, REMOVE_INSTANCE, SET_LABEL, a group with members, SUB_ENABLE, the types, enums and codes of Describe, an accepted ACTION, unknown families and ops |
| `validateLayout` | 145 | 4 of 116: instance 255, a module whose loop failed |
| hwcaps `resolveFixedAfGroup` | 114 | 9 of 120: mixed peripherals or units in a group, a unit found twice, a group of chip selects only, the limits on chip selects and claims |
| `Core::boot` | 79 | 3 of 128: a core without its system instance, a record past the capacity |
| `Engine::copyStoreToApp` | below 75 | none |

A line counts as run when any part of it ran, so an untested side of a one-line `if` isn't in this table: step 1
looks for those by branch. The host's tests against vdev also send commands; they weren't measured.

- **`copyStoreToApp`** divides by the program unit before it checks it for zero. The unit comes from
  the flash driver, where it is a constant. On the Cortex-M7 a division by zero gives 0 and the function then refuses,
  so moving the check up changes no result there. On a PC the division traps, so the test of a zero unit
  can't run on the old code.
- **Who runs what:** `resolveFixedAfGroup` runs on the H723, in the F411 aux when it checks a CONFIGURE, and in the
  host's allocation solver. The S3 has a GPIO matrix and never calls it, but links it.
- **`tools/hil.py`** names `command_service.cpp` in `AFFECTED_GENERIC`, so a change to it also runs the bare cases
  on the generic S3 image.

## Steps

### Part 1 — the cloud session

1. **Tests on the old code,** in a commit of their own, for the lines and branches above. A refusal that an
   earlier check makes unreachable moves unchanged, and the PR names it. New `hwcaps` tests are new cases at
   the end of `test_checker.cpp`, because PR 503 changes the existing ones.
2. **The comparison** (D-71). A program outside the repo is built twice, against the merge base and against the
   branch, and gives both the same random input from a printed seed. Its two outputs must be equal.
   - *Commands:* `CommandService::handle` with valid, cut, extended and unknown requests of every family and op, with
     small reply buffers, armed and disarmed. It compares the reply, `takeAfterReply()` and the pending layout.
     Values that depend on time or memory are masked.
   - *Layouts:* `validateLayout` with random entries on the S3 and H723 boards, compared by the status of each entry.
   - *Pins:* the checker with random claims, groups and commits on the H723, F411 and S3 boards, compared by
     conflict, index, pin, unit and resolved pins.
   - *Start-up:* `boot()` from random saved layouts, also in safe mode, compared by instance states, flags, creation
     and tick order, and diagnostics.
   - It counts how often each result and detail came up. One that a function can return and that never came up is
     named in the PR, with the test that covers it.
   - Build it before step 3 and run it after each of the steps 3 to 6. Each run takes about a minute.
3. **`dispatch` by topic** (D-70). It becomes a `switch` that calls one method per family.
   - `command_system.cpp`: System, with functions of their own for GET_INFO and the task statistics.
   - `command_layout.cpp`: Layout and Param. `command_groups.cpp`: Group. `command_describe.cpp`: Describe and
     `prepareDescriptors()`.
   - `command_service.cpp` keeps `handle`, `dispatch`, Action, and the OTA, aux update, capture and test generation
     methods, which are below the limit. The small helpers that several files need go to
     `priv_include/command_helpers.hpp`.
   - The files join `core_sources`. `AFFECTED_GENERIC` gets `src/command_*.cpp`, and `test_runner.py` the new paths.
   - Watch the order of the checks: SET_NAME and BENCH_STALL come before the check for trailing bytes that all other
     System commands share, and Group checks the room for its reply before it refuses an unknown op.
   - Tests: `native test` with the command, group, layout, OTA and capture cases; `test_runner`.
4. **`validateLayout`** becomes its checks on one entry, the capacity of the loop links, the cycles and the
   dependencies, in the same file and order. Tests: the `Layout` cases.
5. **`Core::boot`** becomes its numbered steps, as private functions in `core.cpp`: the loaded configuration, the
   factory layout, validation, the records, the instances, the tick order. Loops are still created before the
   modules, and safe mode still returns before the first loop. Tests: the `Boot`, `Safe mode` and `Layout` cases,
   `test_core_system_settings`, `test_configurable_loops`.
6. **`resolveFixedAfGroup`** becomes the checks on the members, the candidate units, and the match of one candidate, in
   `checker.cpp`, without heap allocation. `delta.unit_count` is restored after a candidate that fails. Tests: the `hwcaps
   checker` cases, `host_allocation_tests`, the aux-native configure cases.
7. **`copyStoreToApp`** checks the program unit before the division (D-59), with a test of a zero unit in the same
   commit. Tests: the `fw_update` cases.
8. **The limit blocks:** the four folders leave `NOT_SPLIT_YET` in `tools/tidy.py`. The case in `test_tidy.py` for a folder that
   only reports moves to `host/gui/`. Tests: `test_tidy.py`.
9. **Code, frames and sizes on Arm.** `fw-h723` and `aux-f411` before and after, in the same folder and with the same
   version string: [`tools/compare_code.py`](../../docs/development.md#comparing-firmware-code-toolscompare_codepy) shows that only the split functions and their callers changed, and
   `tools/size_trend.py measure` gives sizes and frames. The PR has both tables. The F411 bootloaders must not change.
10. **Docs:** the core README's file table, design §6, the roadmap, the copies in `tools/dup/baseline.yaml`, and the Q8 check
    [q4-h723-aux-links](../hardware-checks/q4-h723-aux-links.md), which gets the F411's changed pin check (D-72).

A split function should end at about 40 or below, so that the next case doesn't pass the limit.

### Part 2 — the bench PC

With `/bench-run <pr>`, on unloaded boards without a motor or driver supply. No aux harness is needed.

- **B0. The ESP32-S3's code,** without a board. The S3 normal, bench and generic images and the S3 aux SPI and I2C images,
  from the merge base and from the branch in the same folder. **Pass:** `tools/compare_code.py` shows only the split
  functions and their callers. No frame is over 1,024 bytes. The PR gets the sizes.
- **B1. ESP32-S3:** `python tools/hil.py run --suite bare-bench --generic`. It has the layout, safe mode, safety and stack
  cases. **Pass:** every case passes or is deferred for equipment, with no stack mark more than 256 bytes worse than its
  baseline.
- **B2. H723:** `python tools/hil.py run --board h723 --suite recovery`, which needs the fixture on NRST and the LED. It has
  the install, confirm and rollback cases and then the bare ones. **Pass:** as in B1.
- **B3. H723 safe mode,** by hand, as no case covers it. Record the layout, then flash the
  [`crash` image](../../docs/bench.md#stm32h723-bare-board-checks) and send `bench-crash` three times, each as soon as `info` answers
  and within 30 s of the start, when the crash counter clears. **Pass:** `info` then shows safe mode and no running
  loop, and `instances` still lists the saved layout, offline. After `exit-safe-mode` the layout runs again.
- **B4. Restore** the normal images and layouts, disarmed. Hardware log and board notes.

## Gate

- A planted function above 75 in `firmware/` and one in `hwcaps/` fail `tools/tidy.py` in the session. CI's side of the limit was
  shown in Q7a.
- Part 2. No `ci:full`: nothing depends on the host's architecture.

## Exit criteria

- No function above 75 in the four folders, and one there fails the check.
- The new tests pass on the old and on the new code, but for the zero program unit. The existing ones are unchanged.
- The comparison finds no difference in at least a million commands and as many pin checks, and 100,000 layouts.
- Part 2 passes.
