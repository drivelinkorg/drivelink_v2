# Static analysis — Roadmap

How the [design](design.md) gets built. The phase table is in
[status.md](status.md), the decisions in [decisions.md](decisions.md), and
each phase's progress, results and handoff in its PR description. When a
phase starts, its detailed plan is made with the user and recorded once in
`phase-<id>.md`, linked from its section here.

Sizes are changed lines of code, tests and docs, without generated outputs.
Q1, Q2a, Q3 and Q4 can start at the same time. Q2a and Q4 both edit the firmware's
CMake files, so expect a small conflict in whichever merges second.

---

## Q0 — Plan

**Scope:** this folder, the root `CLAUDE.md` row and the decision index.

**Depends on:** none.

**Gate:** the affected checks.

---

## Q1 — Lint of Python, shell and workflows

**Scope:** design §7.
- The `lint` check with ruff, shellcheck, actionlint and zizmor, its CI job, the pinned
  tools in the setup scripts and `doctor.py` (D-30), and its place in `quick`.
- Every finding of the chosen rules fixed, or suppressed with a reason.
- The rule on bare suppressions, for all tools.
- The jscpd upload to code scanning removed (D-17), with its write permission, and the
  old results deleted from GitHub after the merge.

**Plan:** [phase-q1.md](phase-q1.md)

**Size:** about 1000 to 1300 lines, most of them small edits.

**Depends on:** Q0.

**Gate:** the PR selects every job. It records what `quick` takes before and after. Part 2 on
the bench PC checks `lint` on Windows and runs the S3's bare HIL suite, for the changed
bench scripts.

---

## Q2a — One warning policy

**Scope:** design §3, without the frames.
- The shared helper, used by every first-party C++ target, tests included (D-16, D-35), and
  the test that keeps it so.
- Every finding fixed (147 on all compilers), and the `-Wno-` flags removed.
- `[[nodiscard]]` on the firmware's result types and `Err` functions (D-32, D-33).
- `tools/compare_code.py`, which compares the machine code of two builds (D-34).

**Plan:** [phase-q2a.md](phase-q2a.md)

**Size:** about 1000 to 1400 lines.

**Depends on:** Q0.

**Gate:** `ci:full`. The machine code of every image before and after, the ESP32-S3's in
Part 2 on the bench PC. A difference in boot, update or safety code gets a bench run there;
any other goes to Q8's checklist rows.

---

## Q2b — The stack-frame limit

**Scope:** design §3.
- Frames measured on the S3, S3 aux, F411 app and bootloaders, and the fixture.
- Every frame over 1,024 bytes reduced (D-8): eight functions, among them `main` of the F411
  bootloaders (D-45, D-46).
- The limit in the shared helper for all microcontroller builds, and the step in
  `docs/adding-a-target.md`.

**Plan:** [phase-q2b.md](phase-q2b.md)

**Size:** about 500 to 700 lines.

**Depends on:** Q2a.

**Gate:** `ci:full`. A table of the frames before and after. A bench run of the H723's
update and rollback for the change to `runBoot`, and of any other boot or update code it
changes (D-18): the F411 bootloader. The diag and aux link code goes to Q8's hardware checks.

---

## Q3 — Nightly sanitizers

**Scope:** design §4.
- The nightly workflow, its parallel parts and its tracking issue.
- The undefined-behaviour and address builds of `native`, `aux-native` and the host
  tests, and the existing thread build.
- What they find, fixed. A product bug is shown to the user first.

**Plan:** [phase-q3.md](phase-q3.md)

**Size:** about 500 to 700 lines. The first runs found nothing to fix.

**Depends on:** Q0.

**Gate:** one nightly run with every suite clean.

---

## Q4 — Firmware layers and banned calls

**Scope:** design §5.
- The cycles removed as design §5 lists them, with the new `os_base` component (D-13,
  D-26, D-36), on the ESP-IDF, STM32 and native builds.
- `tools/layers.py`, the table with every component of the main and the aux firmware,
  the exceptions with their reasons, and the banned calls.
- The `layers` check in `quick` and in CI on pull requests (D-15).
- The known deviations fixed.
- Tests that each rule fails as it should:
  - assignment: a main and an aux component without a row; a row without a folder;
  - direction: an upward include; a CMake dependency without an include;
  - exceptions: a reversed one, an unused one, one without a reason, and a header outside
    the entry;
  - cycles: one made only of exceptions;
  - platforms: a made-up third platform that includes another; a written exception
    between platforms; one target that includes another;
  - headers: an ambiguous one, an unknown one, and a FreeRTOS wrapper that must not count
    as a dependency on STM32;
  - a platform header in shared code, and each banned call;
  - selection: a change in each covered area selects `layers` in CI.
- The layer table described in `firmware/README.md`, and the steps in
  `docs/adding-a-target.md` and `docs/adding-a-module.md`.

**Plan:** [phase-q4.md](phase-q4.md)

**Size:** about 2000 to 2500 lines.

**Depends on:** Q0.

**Gate:** the affected checks, which build every firmware target. The image sizes before
and after. Part 2 on the bench PC runs the bare boards (D-39); the wired aux, generic-image
and fixture runs go to Q8's checklist rows.

**Notes from earlier phases:**
- (Q2a) [`tools/compare_code.py`](../../docs/development.md#comparing-firmware-code-toolscompare_codepy) compares the machine code of two builds.
  A function that only moved to another file shows as `gone` in the old object file and
  `new` in the other, with the same code. `--diff NAME` shows both. Every other
  difference needs its reason in the PR.
- (Q2a) A new component calls `drivelink_warnings()`, and its functions that return `Err` are
  `[[nodiscard]]`. `tools/tests/test_cmake_warnings.py` fails without them.

---

## Q5a — clang-tidy for the firmware and shared libraries

**Scope:** design §6 for `firmware/`, `aux_controller/`, `protocol/` and `hwcaps/`.
- The profile, the check and its CI job, over the native and the STM32 builds (D-55 to D-58).
- Every finding fixed, or suppressed with a reason.
- Complexity reported, not blocking.

**Plan:** [phase-q5a.md](phase-q5a.md)

**Size:** about 900 to 1,200 lines.

**Depends on:** Q2a and Q4, which change the same code first.

**Gate:** the affected checks, and one push with a planted finding. The machine code of every image
before and after, the ESP32-S3's in Part 2 on the bench PC. The PR records the time of the check.

**Notes from earlier phases:**
- (Q2a) Check a fix that must not change behaviour with
  [`tools/compare_code.py`](../../docs/development.md#comparing-firmware-code-toolscompare_codepy): a cast, a rename or a `const` gives the same code.

---

## Q5b — clang-tidy for the host

**Scope:** the same profile for every product file under `host/`, the ROS packages included (D-64).
- Two checks with a CI job each, for the host build and for ROS, which analyse everything whenever a file
  they read changes (D-56, D-63).
- Every finding fixed, or suppressed with a reason.
- The complexity of all of it reported, and the lists of Q7 updated.

**Plan:** [phase-q5b.md](phase-q5b.md)

**Size:** about 1,000 to 1,300 lines.

**Depends on:** Q5a.

**Gate:** the affected checks, and one push with a planted finding for each job.

**Notes from earlier phases:**
- (Q5a) `tools/tidy.py` holds the builds, the folders and the ESP-IDF list as constants; a second job needs
  a choice between two such sets. The rule on uninitialised members wants a default for each
  member, but GCC refuses an incomplete brace list only for members without one. A struct that is
  filled that way keeps its members and is suppressed, as `TickContext` is.

---

## Q6a — CodeQL and QML style module

**Scope:** design §7.
- CodeQL for Python, JavaScript and workflows on pull requests, C++ weekly.
- Every finding fixed or suppressed with a reason before it blocks.
- qmllint for the style module in the Linux host job.

**Plan:** [phase-q6a.md](phase-q6a.md)

**Size:** about 1,000 lines.

**Depends on:** Q1, which clears the old results from code scanning. That happens after
Q1's merge ([M1](phase-q1.md#after-the-merge--the-bench-pc)): check that it was done.

**Gate:** the affected checks, one run of the weekly workflow on the PR, and one started by hand
after the merge.

---

## Q6b — Size and stack trend

**Scope:** design §8.
- `-fstack-usage` in the shared helper, and a map for the fixture.
- `tools/size_trend.py`, which measures 12 images and writes the issue with its history.
- The nightly workflow, which reuses the compiler caches of CI.

**Plan:** [phase-q6b.md](phase-q6b.md)

**Size:** about 700 to 900 lines.

**Depends on:** Q2b.

**Gate:** one run of the workflow on the PR, which posts nothing, and one started by hand after the
merge, which writes the issue. Part 2 on the PC, without a board: the machine code of the ESP32-S3
images before and after the flag, and the tool on Windows.

**Notes from earlier phases:**
- (Q3) `update_issue` in `tools/ci_result.py` opens, edits and closes one issue per label for
  runs that pass or fail. A trend that is always open needs its own body.

---

## Q7a — Splits in the CLI and vdev

**Scope:** the 5 functions design §6 lists for Q7a. The complexity limit
then blocks for `host/cli`, `host/vdev`, `host/agent` and `host/config_yaml`: everywhere but in the
folders that `tools/tidy.py` lists as not split yet (D-67).

**Plan:** [phase-q7a.md](phase-q7a.md)

**Size:** about 2500 to 3000 lines, mostly moved.

**Depends on:** Q5b.

**Gate:** the affected checks.

---

## Q7b — Splits in the host library

**Scope:** the functions design §6 lists for Q7b, most of them in the pin allocation. The
limit then blocks for `host/libdrivelink`.

**Plan:** [phase-q7b.md](phase-q7b.md)

**Size:** about 3000 lines, mostly moved.

**Depends on:** Q5b.

**Gate:** the affected checks. The allocator gives the same result as before on every
board and layout its tests cover.

---

## Q7c — Splits in the firmware and `hwcaps`

**Scope:** the functions design §6 lists for Q7c. The limit then blocks for the firmware,
aux and shared libraries. No change to command order, validation order or reply codes.
Also the zero check that `copyStoreToApp` in `fw_update/src/engine.cpp` makes after its division
(D-59), moved up.

**Plan:** [phase-q7c.md](phase-q7c.md)

**Size:** about 1,500 to 2,000 lines, mostly moved.

**Depends on:** Q5a and Q2b.

**Gate:** the affected checks. Frames and image sizes before and after. Part 2 on the bench PC runs
start-up and safe mode on the S3 and the H723 for the change to `boot` (D-18), the bare suites for
the command handling, and the H723's update and rollback for the change to its loader (D-59). The
F411 aux, whose pin check changes too, goes to Q8's checklist rows (D-72).

**Notes from earlier phases:**
- (Q2a) A split changes the code of the function it splits.
  [`tools/compare_code.py`](../../docs/development.md#comparing-firmware-code-toolscompare_codepy) shows that no other function changed.
- (Q7a) `tools/tidy.py` only lists the functions above the limit in the folders of its `NOT_SPLIT_YET`. Each phase
  of Q7 removes its folders there.

---

## Q7d — Splits in the ROS packages

**Scope:** the complexity rule ignores macros (D-73). Of the functions design §6 lists for Q7d (D-65), only the mapping's
`resolve` is then above the limit: it is split, and the limit blocks for `host/ros`. No change to the plugin's lifecycle,
real-time or command code.

**Plan:** [phase-q7d.md](phase-q7d.md)

**Size:** about 400 to 600 lines, mostly moved.

**Depends on:** Q5b.

**Gate:** the affected checks, whose `ros` job runs the integration tests on both distributions.

---

## Q7e — Splits in the GUI

**Scope:** the 11 functions design §6 lists for Q7e (D-66). The limit then blocks for `host/gui`. No
change to the order of close, ARM, DISARM and lease steps, to what a stale reply may do, or to a text.

**Plan:** [phase-q7e.md](phase-q7e.md)

**Size:** about 3000 to 3500 lines, mostly moved.

**Depends on:** Q5b, and Q7a for the list of D-67.

**Gate:** the affected checks. Every scenario of the GUI renders the same screen as before (D-75).

**Notes from earlier phases:**
- (Q7c) `test_tidy.py` tests the folders that only report with a file of `host/gui/`. When the last folder leaves
  `NOT_SPLIT_YET`, that case goes with the list.

---

## Q8 — Bench run

**Scope:** the hardware checks of all firmware the earlier phases changed (D-18), on the
bench PC, from one `main` commit.

| Board | Checks |
|---|---|
| ESP32-S3 | The bare-board HIL suite on the normal and the bench image; OTA with confirm and rollback |
| STM32H723 | The bare-board HIL suite; loader, update and rollback |
| Aux on S3 and F411 | Bare link, steady run, boot, hold and update |
| RP2350 fixture | Its self-checks and one run of the HIL suites that use it |

- The checks that earlier phases deferred here (`python tools/hwchecks.py list --phase static_analysis:Q8`), each closed or explained.
- **Pass:** every suite passes, each task keeps more than 1 KB of stack free, and no
  stack mark is more than 256 bytes worse than its baseline.
- A failure is traced over the merged phases and fixed here. A fix that needs its own
  design goes to the user.
- When everything passes, the initiative is finished.

**Size:** fixes only.

**Depends on:** every other phase, and [hw_tests](../hw_tests/roadmap.md) T8 and T11
(hw_tests/D-16): the runner then holds the aux cases and flashes the F411 through ST-Link.
For the pairs of its harness A (the H723 with the F411 on both buses and with the S3 aux on
I2C), run the old `aux_hil_bench.py` once beside the runner, so that a failure can be placed.
The S3 aux on SPI and the S3 main's pairs follow in hw_tests T12 (hw_tests/D-50).

**Gate:** the bench runs. Equipment that is missing leaves its check deferred in the
checklist.
