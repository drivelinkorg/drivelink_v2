# Q5a — clang-tidy for the firmware and shared libraries

The plan for phase Q5a of [Static analysis](roadmap.md#q5a--clang-tidy-for-the-firmware-and-shared-libraries),
agreed on 2026-12-26. Progress, results and the handoff are in the PR description. It
implements design §6, with D-2, D-3, D-5, D-16, D-20, D-21, D-22, D-24, D-34 and D-55 to D-59.

**Goal:** clang-tidy checks every product file of the firmware, the aux firmware, `protocol/`
and `hwcaps/` that the native or an STM32 build compiles, on each pull request that touches them.
It starts with no finding, and one command reproduces it on a PC.

**Not in scope:** the host (Q5b), `fixture/`, tests (D-16), the ESP-IDF files, a complexity limit
that blocks (Q7), the division in `copyStoreToApp` (Q7c, D-59), any change to what a device does.

**Size:** about 900 to 1,200 lines. Difficulty 5, importance 7.

**Where:** Part 1 in a cloud session, Part 2 on the bench PC.

## What was measured

At `060cd69c` with clang-tidy 22.1.8 on Windows, 13 threads:

| Build | Files | Time | Findings with the profile |
|---|---|---|---|
| Native and aux native | 143 | 34 s | 40 |
| H723 and F411 (SPI), files the native builds lack | 76 | 9 s | 8 more |

- **A third of the native files** took 31 s on 4 threads, so everything should take 2 to 3 minutes on
  GitHub's runner.
- **A wide profile** has 416 findings in the native files, mostly style: 206 on `#pragma once`,
  85 on special member functions.
- **None that was read is a live bug.**
- **The STM32 files compile** under clang without an error, given `--target=arm-none-eabi` and the
  include folders of the Arm GCC (`arm-none-eabi-g++ <cpu flags> -E -v -x c++ -`). The rule on fixed
  addresses has 78 findings there, all registers, so it is off.
- **36 of the 255 product files** were in none of these builds. `i2c_transport.cpp` needs the
  F411 build with the I2C link, `m7b_bench.cpp` the H723 build with
  `DRIVELINK_H723_BENCH_STARTUP=selftest`. The other 34 need ESP-IDF, whose own clang is version 19.
- **Complexity over 75:** `dispatch` 340, `validateLayout` 145, `resolveFixedAfGroup` 114, `boot` 79,
  as in design §6. None in the STM32 files.
- **cppcheck 2.19,** the one run of D-24, had 13 lines of output. One is real, the division of D-59.
  Five are false (linker symbols, a pointer into the caller's span, an output parameter), one is a note
  on a register address, and six are files it couldn't parse.

## The profile

In `.clang-tidy` at the root, so that an editor shows the same findings. Every rule but the last one
fails the check.

| Rules | Findings |
|---|---|
| `clang-analyzer-core.*` without `core.FixedAddressDereference`, `clang-analyzer-cplusplus.*`, `-deadcode.*`, `-unix.*`, `-security.*` | 1 |
| `cppcoreguidelines-pro-type-member-init` | 13 |
| `bugprone-implicit-widening-of-multiplication-result` | 12 |
| `bugprone-invalid-enum-default-initialization` | 7 |
| `bugprone-unchecked-optional-access` | 6 |
| `bugprone-too-small-loop-variable` | 6 |
| `cppcoreguidelines-init-variables` | 2 |
| `bugprone-incorrect-roundings` | 1 |
| `bugprone-use-after-move`, `-dangling-handle`, `-infinite-loop`, `-integer-division`, `-sizeof-expression`, `-suspicious-memory-comparison`, `-undefined-memory-manipulation`, `-empty-catch`, `-macro-parentheses`, `-unused-return-value` (a cast to `void` is allowed, as in D-32) | 0 |
| `cppcoreguidelines-slicing`, `performance-unnecessary-value-param`, `performance-for-range-copy` | 0 |
| `readability-function-cognitive-complexity` at 75 | reported only |

Linux can differ by a few. A rule that turns out to be noise there is raised with the user, not
dropped.

## Steps

1. **`tools/tidy.py` and `.clang-tidy`.**
   - It configures `native`, `aux-native`, the H723 build (normal and `selftest`) and the F411 build (SPI
     and I2C) in `build/tidy/`, with a compilation database and without building.
   - It analyses each first-party product file once, in the first of these builds that has it, in
     parallel. Headers count, except vendored, generated and test ones.
   - It prints each finding once as `file:line: rule: message` and the link on how to suppress it, then the
     functions above the complexity limit.
   - It fails closed. These are errors, not passes: a file that doesn't compile, a crash, and a product
     file that no build has. The ESP-IDF folders are a short list in the tool with the reason; an
     entry that matches no file is an error too.
   - `tools/tidy.py [FILE...]` analyses only the files named.
   - Tests in `tools/tests/test_tidy.py`, with canned databases and output, so they need no clang-tidy.
2. **The program** (D-58). `tools/tidy.json` holds the version and, for Linux on x86-64 and arm64 and for
   Windows, the PyPI wheel's address and SHA-256. The check downloads it once, checks the hash and
   unpacks it in `~/.cache/drivelink/clang-tidy/<version>`, with the standard library only. The wheel has
   clang's own headers. Tests: a wrong hash, a second run without a download, a platform without a wheel.
3. **Findings,** in commits by rule. A fix changes no behaviour.
   - **Suppressed with a reason** where the code is right and a fix would change it: the page buffers in
     `w25q64.cpp` that the next call fills, the linker symbols in `boot_main.cpp`, and the rounding in
     `dutyToCompare`.
   - **Boot, update and safety code** keeps its machine code. If a fix there changes it, suppress the
     finding instead.
   - **Proof:** build `fw-h723` and `aux-f411` at the merge base and at the end in the same folder, and
     compare them with `tools/compare_code.py` (D-34). Each difference is in the PR with its reason.
     One outside boot, update and safety code also gets a check for Q8 in `plans/hardware-checks/`.
   - Tests: the native test nearest to each change.
4. **Check and job.** `clang-tidy` in `tools/validation/`, not in `quick` (D-21), with every folder it reads
   in its inputs. Its CI job runs in the `image-arm` image, on drafts too, and is in the `needs` of
   `ci-passed`. In a cloud session it runs in the same image. On Windows it runs natively, with
   the compilers of `native` and `fw-h723`. Tests: the plan, the selection, and the jobs against `ci.yml`.
5. **Docs.** `docs/development.md` (check, job, how to run it on one file, how to raise the pin), the validator
   README, `docs/cloud.md`, `docs/adding-a-target.md` (add the target's build to the tool),
   `.vscode/tasks.json`.

**Stop and ask** when a finding turns out to be a live bug, when Linux has more than about 20 findings beyond
the 48, when the job takes longer than 6 minutes, or when the same CI job still fails after two attempts.

## Part 2 — the bench PC

With `/bench-run <pr>`, on the final code. No board needed.

- **B0. ESP32-S3 code.** In one folder, build the merge base and then the branch, and compare them with
  `tools/compare_code.py`: the main firmware (generic image), the aux images (SPI and I2C) and the HIL app.
  **Pass:** each difference is listed in the PR with its reason. If boot, update or safety code differs,
  the change is taken back or gets its board run here (D-18). Any other gets a check for Q8.
- **B1. The check on Windows.** `python tools/validate.py --only clang-tidy --force`. **Pass:** no finding, and
  the time is in the PR.

## Gate

- One push with a planted finding in a native and in an STM32-only file, where the job reports both,
  reverted in the next commit.
- The comparison of the Arm images (step 3) and of the ESP32-S3 images (B0).
- No `ci:full`: nothing depends on the architecture.

## Exit criteria

- `clang-tidy` passes on the whole tree and blocks in CI, with its time in the PR.
- Every first-party `.cpp` in scope is analysed, or in the ESP-IDF list.
- Each suppression names its rule and a reason.
- Every function whose machine code changed is listed and explained.
