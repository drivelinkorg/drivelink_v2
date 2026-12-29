# T14 — One fixture suite

T8 is merged in #556. D-23 and HWT-03 put the measurements on the board
adapter. D-37 calls for a parallel trial using the two main-board locks.
The user approved qualifying parallel execution for the unwired `clock`
group and running the bench steps in Part 2 on the bench PC with `/bench-run`.

## Steps

1. Move the fixture channel maps, pin and timer choices, and differing limits
   and transport setup into `host/test/bench/`. Reuse the measurement helpers
   in `host/test/hil/_fixture_checks.py`. Exercise both adapters with the fake
   device and fixture in `test_fixture_checks_unit.py` and the adapter tests.
2. Run both boards through one measured case module. Keep the S3 stall-reset
   and shared-timer force cases, the encoder filter and watchdog assertions,
   and per-board signal cleanup. Start H723 clock measurement after the
   configuration reboot and count time from the first valid comparison sample,
   preserving its 60 s minimum and both comparison bounds. Test the timing
   and coverage ledger offline, including wired and generic exclusion.
3. Add the explicit `run all clock --parallel-clock` trial, with offline
   coverage for selection, lock isolation and stopping. In Part 2, compare
   a serial baseline with three overlapping runs of the same unwired cases
   on both mains. Keep parallel execution only if all six board runs pass
   on the first attempt within their existing limits. Fixture runs stay serial.
4. Reconcile `coverage.toml`, the selection tests and the docs in the draft.
   Keep the original implementation at the baseline commit for the bench
   comparison. The cutover requires requalification before the PR is ready.
   X9b already closed `s3-fixture-suite`.

## Bench

- B0. Verify the board identities, fixture wiring in the inventory, idle
  locks, saved layouts and disarmed state. The inventory records both
  harnesses installed and both boards unloaded, with the driver supply off.
- B1–B2. Run the old S3 and H723 `measured` suites separately. Confirm the
  wiring immediately before each run and preserve the reports and ELF hashes.
  Use baseline commit `aecd8329` (T9a and SIM7, with the old suites) and the PR head
  in the same bench worktree with the T9a inventory. Both revisions use stored
  wiring confirmations. Ask for each measured run as agreed for Part 2.
  Set one `DRIVELINK_VERSION_FULL` value for both revisions so their builds
  can retain the same binaries. Use the same host CLI and verify the hashes
  in each report even when the build folders were reused.
- B3–B4. Run the unified S3 and H723 `measured` suites separately, again asking
  before each run. Match the normal and bench ELF hashes to B1–B2. Compare
  like-for-like captures at fixture resolution, retain the existing limits
  and report timing uncertainty on bracketed measurements. Record the
  elapsed time per group and restore both boards. Protocol v4 specifies a
  30 MHz capture clock, 1 µs clock readings and per-measurement tolerances.
- B5. Run one serial `clock` baseline and three same-firmware overlapping
  trials of source timing, idle clock and clock under traffic. Check first
  attempt results, report timing metrics and wall time, and verify both
  boards restored. Keep the runner serial if the trial misses a limit.

## Gate and exit

CI `hil-unit` and `validate.py quick` cover the offline changes. Additional
qualification is the bench comparison above with both image hashes verified,
no coverage lost, and recorded pass results before removal of the old cases.
The fixture protocol, firmware and bench approval rules stay as documented.
Estimated 800–1,400 changed lines, difficulty 6, importance 6.
