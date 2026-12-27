# X9b — Host and tool tests; the gate refuses `existing`

Agreed on 2026-12-27. The
[roadmap](roadmap.md#x9b--host-and-tool-tests-the-gate-refuses-existing) gives the
area, and design §11 and the roadmap's "Every reduction phase" give the ownership
rule. Progress, validation and handoff are in the draft PR.

X9b covers `host/test/`, `tools/tests/`, `tools/gen/tests/`, `tools/hwcaps/tests/`,
`hwcaps/test/`, `guide/tests/` and `host/ros/drivelink_hardware/test/`. At `main`
`a44ff837` the gate holds 898 groups. The 202 that are still `existing` are all
X9b's: 117 in `host/test/`, 33 with a copy in the ROS plugin's tests, 42 in
`tools/tests/` and 10 in the other folders. A local deep run on that commit reports
no near-miss or semantic group owned by X9b that scores 5 or more. The CRC-16 group
that scores 6 has copies in `protocol/` and `fixture/`, which were X2's and X8's.

Decisions taken while planning: D-66 (the HIL fixture suites), D-67 (how far to
reduce), D-68 (the ROS check scripts) and D-69 (`existing` and `--init` go).

Difficulty 5, importance 5. One PR, an estimated 3,000 changed lines (the baseline
file is written by `dup.py`).

## Rules for this phase

- Only test code, test support, bench and check scripts, `tools/dup.py` and docs
  change. No other production source does.
- Every test case keeps its name and what it checks. Shared code holds fixtures,
  set-up and look-ups. The steps and checks of one case stay in that case, as
  `test-arrange` with a reason (D-67). The HIL fixture measurements are the
  exception (D-66): both boards run the same measurement.
- The HIL cases keep their markers, pins, capture channels, tolerances, evidence
  names and order of device commands.
- No shims: a helper's old copies are deleted in this PR.
- A copy that stays gets a real category (design §6) and a reason, under D-38.
  Don't use `temporary`.
- PR 500 is changing `tools/tests/validate_tests/test_affected.py`. Its one group is
  only categorized; the file stays as it is.

## Part 1

This session runs on the user's PC, so the Windows run of the changed `dup` check is
part of step 7. Both boards are unplugged, so the bench is Part 2.

1. **Starting point.** On the base: the list of test cases and results of every
   Python test folder in scope, the `host_tests` cases and assertion counts, the
   collected HIL cases, and `ros_state_check.py --mock`, `ros_command_check.py --mock`
   and `ros_bringup_check.py --mock` in WSL.
2. **HIL fixture suites.** `host/test/hil/_fixture_checks.py` gets the capture,
   clock, status and wait helpers and the measurements both boards make (D-66).
   Tests: new offline tests in `host/test/hil/tests/` for the pulse, duty and clock
   calculations; the same cases collected.
3. **Host C++ tests.** Shared support for the planning device snapshot, the solver's
   infeasible results, the scripted peer of `test_host.cpp` and `test_async.cpp`, and
   the config type built from a descriptor. Tests: the `host_tests` files changed.
4. **Host scripts.** One module for what the three ROS check scripts share (D-68),
   and helpers for the smoke, bench and frame-proxy scripts and the bench library's
   tests. Tests: the `--mock` runs in WSL, the bench library and harness unit tests,
   the bench script tests.
5. **ROS plugin tests.** Helpers for a claimed and armed resource manager and for
   resolved bindings. Tests: `test_mapping` and `test_integration`.
6. **Tool, hwcaps and guide tests.** One patched-runner helper for the validate
   scheduler tests, one H723 image and flash builder for the bench tools' tests, and
   one case loop for the generator tests. Tests: the files changed.
7. **Baseline and gate.** `python tools/dup.py update`, then a category and a reason
   for every group that stays. Then `existing` and `update --init` go: a baseline
   entry with that category, or with none, is an error that names the entry (D-69).
   Update `tools/dup/README.md`, `docs/development.md`, the `review-pr` skill, design
   §5 and the test READMEs. Tests: `tools/tests/dup`, then the gate on Windows.

## Part 2 (bench, `/bench-run`)

The Pico's firmware doesn't change, so it isn't flashed again.

- **B1.** ESP32-S3: `python tools/hil.py run --suite fixture`. With the H723's
  fixture wiring in place too, this is also the open check
  [s3-fixture-suite](../hardware-checks/s3-fixture-suite.md).
- **B2.** H723: `python tools/hil.py run --board h723 --suite fixture --confirm-pins`.

## Gate and exit criteria

- The affected checks in CI. No `ci:full`.
- The list of test cases is the same before and after, except for the `dup` tests of
  `existing` and `--init` and the tests this phase adds. A lower assertion count is
  explained in the PR.
- The three `--mock` runs give the same verdicts before and after.
- No `existing` entry is left, the gate refuses one, and it reports 0 new, grown,
  changed or stale groups.
- B1 and B2 pass, and each board's normal image and layout are restored.
