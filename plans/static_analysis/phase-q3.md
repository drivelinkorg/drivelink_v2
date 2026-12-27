# Q3 — Nightly sanitizers

The plan for phase Q3 of [Static analysis](roadmap.md#q3--nightly-sanitizers), agreed on
2026-12-26. Progress, results and the handoff are in the PR description. It implements
design §4, with D-2, D-7, D-20, D-21 and D-41 to D-44.

**Goal:** every night the native, aux and host tests run with the address,
undefined-behaviour and thread sanitizers. A report from any process fails the run and
opens one tracking issue. One command reproduces it on a PC.

**Not in scope:** sanitizers on normal pull requests (D-7), the GUI and the ROS plugin, a
thread build of the native tests, any change to the product code.

**Size:** about 500 to 700 lines. Difficulty 4, importance 7.

## What was measured

At `37e726e7` with GCC 15.2 on Ubuntu 26.04 (WSL, 16 threads), `-O1`, address and undefined
behaviour in one build:

| Suite | Result | Time |
|---|---|---|
| `native`: 1,008 cases and 10 smaller programs | Clean | about 1 min; the stall sweep 44 s of it |
| `aux-native`: 149 cases | Clean | 4 s |
| Host and agent: unit, integration, HIL on vdev | Clean within the normal limits | about 5 min; `host-integration` 174 s |
| Thread build: all 202 host unit cases, the concurrency tests | Clean | 82 s and 19 s |

- **The tools do find bugs.** A control with a heap and a stack overflow, a use after free, a
  leak and a signed overflow was reported each time, also with the `operator new` and the
  wrapped `malloc` of `native_tests`.
- **Subprocesses count.** The reports of vdev, the CLI and the probes that tests start reach
  the report folder.
- **False warnings.** The instrumented build gives 5 warnings that the normal one doesn't:
  three in tests, two inside GCC's `std::function` (D-42).

## Steps

1. **CMake.** `cmake/DriveLinkSanitize.cmake` with `DRIVELINK_SANITIZE=address|thread`, for
   `native`, `aux-native` and the host superbuild. It replaces `DRIVELINK_TSAN`. Such a build
   has no `-Werror` (D-42) and three times the CTest limits. It also builds the control
   program. Tests: the compiler-policy guard test.
2. **Runner.** `tools/sanitizers.py` checks that each planted bug of the control is reported,
   runs CTest with the sanitizers' options, and prints each report once as
   `file:line: rule: message`. It fails on a failed test and on a report of any process, also
   when every test passed. Tests: `tools/tests/test_sanitizers.py`.
3. **Checks.** `san-native`, `san-host` and `san-thread`, marked nightly (D-43): only `--only`
   runs them. On Windows they run in WSL. Tests: selection, plans, and that the workflow runs
   every nightly check.
4. **Workflow.** `.github/workflows/sanitizers.yml`: each night, by hand, and on a pull request
   that changes the sanitizer files (D-44). One job per check, no retry. The tracking issue
   shares the code of the red-`main` issue in `tools/ci_result.py`; on a pull request nothing is
   posted. Tests: open, edit and close with the fake GitHub.
5. **Docs.** `docs/development.md`, `host/test/README.md`, the validator README, design §4 and the
   notes for Q5a and Q6b, whose nightly jobs can use the same issue code.

**Stop and ask** when a run finds a product bug, or when the same CI job still fails after two
attempts.

## Gate

- One run of `sanitizers.yml` on the PR with all three checks clean.
- No `ci:full` and no bench run: no code of a device or of a released program changes.

## Exit criteria

- The three checks pass in CI and through `tools/validate.py --only` on the PC.
- A planted bug makes a check fail.
- No pull request that leaves the sanitizer files alone runs them.
