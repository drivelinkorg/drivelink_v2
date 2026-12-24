# G2 — Reliable Windows host tests

The plan for phase G2 of [CI gate](roadmap.md#g2--reliable-windows-host-tests),
agreed on 2026-12-24. Progress, results and the handoff are in the PR
description. It implements design §6 with D-7, D-8, D-19 and D-20.

**Goal:** the four failures of design §6 are explained and fixed at their cause,
and the Windows test stage passes 20 times in CI.

**Not in scope:** splitting `host-hil-vdev` (G3), `tools/validation/`, `ci.yml`
and the rules in `CLAUDE.md` and `docs/` (G1), device firmware, the wire.

## What planning found

- **Timed waits on Windows.** In Qt's MinGW 13.1 a timed wait on
  `std::condition_variable` ends on a 15.6 ms step (64 Hz), also after
  `timeBeginPeriod(1)`; so does `std::this_thread::sleep_for`. A plain
  `WaitForSingleObject` or a high-resolution waitable timer in the same process
  does not. vdev's loops and its safety monitor use such waits.
- **`gui-tune`:** vdev's 100 Hz loop loses 36 % of its ticks that way, measured
  on the PC and equal to the counts in runs 51559244794 and 51259076149. The
  monitor allows 35 ms without a tick and itself looks only every 15.6 ms or
  more, so two missed steps can read as `LoopStalled`. Inferred from the code;
  step 2 checks it.
- **`test_testgen_mock`:** while disarmed, the monitor holds `kStopping` during
  its sweep every 10 ms, and an ARM in that moment gets Busy/`DisarmRaced`
  without effect. `bench/cli.py` repeats a refused `arm`, not the `testgen-run`
  and `cmd-run` that arm themselves.
- **`host-concurrency`:** `blockWriter()` takes 150 ms without an accepted frame
  as a blocked writer. A paused I/O thread looks the same. On the PC a writer
  that was really blocked never went on (16 connections, 12 s each).
- **`gui-aux-update`:** not explained. It ran alone in its last two minutes.

## Steps

1. **Repeat in CI.** A temporary workflow, `.github/workflows/g2-repeat.yml`,
   for this branch only. It repeats chosen tests or the whole stage, and saves
   the stacks of a hung test and its vdev before stopping them. First run: the
   four tests on unchanged code, to reproduce them and measure the waits on the
   runner.
2. **Timed waits (D-19).** One wait for the native backend's periodic task,
   periodic timer, one-shot timer and event, on a high-resolution waitable timer
   on Windows and on the condition variable elsewhere. vdev's aux plant uses it
   too. Test in `host-unit`: 20 ticks of 5 ms finish sooner than 64 Hz allows.
   vdev's README and the `core_os` README follow.
3. **ARM refusals (D-20).** `bench/cli.py` repeats `testgen-run` and `cmd-run`
   on exactly Busy/`DisarmRaced`; the GUI and C++ tests that arm on vdev do the
   same through one helper. Tests: `tools/tests/test_host_retry.py`.
4. **`host-concurrency`.** `blockWriter()` proves with a round trip through the
   I/O thread that the thread ran while no frame was accepted. The other tests
   that use it follow.
5. **`gui-aux-update`.** Find the hang from step 1's stacks and fix it. A bug in
   the library, vdev or GUI goes to the user first.
6. **The same causes elsewhere.** Search the other host tests for fixed waits
   that stand for another thread's progress and for unguarded ARMs.
7. **Proof (D-8).** 20 runs of the whole stage at four workers, over five jobs,
   with no failure. Then the temporary workflow goes.

## Gate

The jobs CI selects for the PR, and the 20 runs of step 7, linked from the PR.
No `ci:full`, no bench: only native code changes.

## Exit criteria

- Each of the four failures has a cause in the PR description, with its evidence.
- 20 clean runs, no retry of a failed test, no removed test, no longer time limit.
- No temporary CI file left.
