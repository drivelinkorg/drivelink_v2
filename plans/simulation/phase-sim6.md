# SIM6 — Fault catalog

[Roadmap](roadmap.md#sim6--fault-catalog) · Design [§5](design.md#5-evidence-bar), [§10](design.md#10-fault-catalog) ·
Decisions D-5, D-36, D-51 to D-54 · [Fault probes of the audit](audit-simulation.md#fault-probes).

**Two parts.** Part 1 is the code, in a cloud session. Part 2 is a short trial on the user's Windows PC, with
`/bench-run`. No board takes part in either. No firmware source, model, fake or existing test changes: a planted fault exists only in
the copy.

**Size:** about 2,300 lines (*estimate*), one PR.

## Files

| File | Holds |
|---|---|
| `tools/faults.py` | The tool |
| `tools/faults/README.md` | Commands, format, how to write a good entry, results, limits |
| `tools/faults/cases.yaml` | Hardware cases with area, behaviors and what stays on hardware |
| `tools/faults/catalog/<area>.yaml` | The entries: `core.yaml` and `imu.yaml` now |
| `tools/tests/test_faults.py` | Unit tests, without a compiler |
| `.github/workflows/faults.yml` | The whole catalog: each night, by hand, and on a PR that changes the tool |

`tools/faults.py` beside a folder `tools/faults/` follows `tools/dup.py`. The folder gets no `__init__.py`, or it would hide the module.

## Format

```yaml
area: core
entries:
  - id: FC-CORE-01
    behavior: REVERT brings back the saved device name.
    fault:
      file: firmware/components/core/src/core.cpp
      old: |-
        m_name = cfg.name;
            if (!m_pending.active()) {
      new: |-
        if (!m_pending.active()) {
    tests:
      - runs: native
        file: firmware/test/native/tests/test_core_persistence.cpp
        case: Device name is live while armed, SAVE persists, REVERT restores and reset clears
      - runs: vdev
        file: host/test/hil/test_identity.py
        case: test_identity
        body: [host/test/identity_smoke.py]
    covers: [S3-06/revert]
    history: none
    history_reason: No recorded defect of this behavior.
```

- **`runs`:** `native`, `aux-native`, `host` (a doctest case of a host program) or `vdev` (a pytest case of the HIL suite on vdev).
  `qemu` comes with SIM8 (D-51, [below](#beside-sim8)).
- **`tests`:** every test named must fail. `body` names the files that hold the steps of a pytest case.
- **`fails_by`:** `assertion` if left out, else `crash`, `timeout` or `build`, with a `fails_reason`.
- **`covers`:** behaviors as `<case>/<behavior>` of `cases.yaml`. An empty list needs a `covers_reason`.
- **`history`:** a list of past defects, each with a sentence and an issue or PR, or `none` with a reason. The text stands on its
  own: `plans/` folders are deleted one day.
- **`cases.yaml`:** for each case its area, pytest node, behaviors (short name and a sentence), and `keep`: what stays on hardware and why.
  A case that nobody has gone through yet has `behaviors: null`.

## Part 1: steps

1. **Catalog and `check`.**
   - Load and check both files. Each problem gets one line with file, entry and field.
   - The old text matches once in the file, with LF line ends on Windows too. The new text differs.
   - **Production sources only:** a list of allowed folders (`firmware/components`, `firmware/platforms`, `firmware/targets`, `aux_controller` without
     its tests, `protocol`, `hwcaps`, `vendor/xio_fusion`). Refused in them: tests, `backend/native/`, `src/native/`, `src/sim/`, `i2c_sim`, `mod_mock`,
     build files, definitions and generated files.
   - The named case exists exactly once in the named file: `cmake_tests.case_names` for doctest, a `def` for pytest. So a renamed test fails in seconds.
   - IDs are unique, and `covers` names known behaviors.
   - The file's name is its area. No file may be called `aux.yaml`: Windows reserves the name, and CI refuses it.
   - `check` becomes a step of `gen`, so `validate.py quick` and the job `native-tests` run it.
   - Tests: a good catalog passes; each rule is broken once.
2. **The copy.**
   - `build/faults/tree/` gets the tracked files and the new ones that git doesn't ignore, as they are in the working tree, without symlinks.
     A second run compares contents, writes only what differs, removes what is gone and keeps the build folders, so builds stay incremental.
   - A lock refuses a second run in the same checkout. Nothing is ever written to the checkout outside `build/faults/`.
   - After a run that was cut off, the next one finds the planted text in the copy and restores it, because contents are compared.
   - Tests, in a temporary git repository: new, changed, deleted, ignored and untracked files; a planted leftover; two runs at once.
3. **`run`: native and aux.**
   - **Order:** configure, build the programs of the chosen tests, run each named test without a fault. Then for each entry plant, build, run, take back.
   - **Reuse** `plans.plan_native` and `plan_aux_native` with their folder moved into the copy, and `cmake_tests.py` for programs and filters. No second list of build
     commands. `CCACHE_BASEDIR` is the copy's root, so the cache of `native-tests` hits.
   - **Verdict** from doctest's XML reporter (`-r=xml`), never from the exit code alone. Exactly the named case must have run.

     | Outcome | When |
     |---|---|
     | `held` | The fault makes every named test fail the way the entry says |
     | `survived` | A named test still passes |
     | `no effect` | The test programs are byte for byte those without the fault, so the fault isn't compiled into them |
     | `wrong failure` | A crash, an exception, a timeout or a build error that the entry doesn't name, or an assertion where it names another way |
     | `bad test` | The named test fails, or doesn't run, without the fault. Its entries don't run |

   - Every build and test has a time limit, and a timeout or Ctrl+C ends its whole process tree.
   - **Exit codes:** 0 all held, 1 an entry didn't hold, 2 the tool couldn't judge (catalog, toolchain, configure, or a build without a fault).
   - **Output:** one line for each entry as it ends, the failing output of what didn't hold, `build/faults/report.json`, and a table with times in the job summary.
   - Tests with a fake build and recorded reports: the five cases of the acceptance below, each outcome of the table, a cut XML, and an entry with two tests of which one survives.
4. **`run`: host and vdev.**
   - The superbuild without the GUI (`-DDRIVELINK_BUILD_GUI=OFF`), through `plans.host_configure` in a build folder of the copy, configured only when a chosen entry needs it.
     Only the needed programs are built.
   - `vdev`: the command comes from the CTest entry of that file (`cmake_tests.ctest_commands`), narrowed to the case and with a JUnit report. A failure counts as an assertion only
     if the report says `AssertionError`; an error in the set-up doesn't.
   - On Linux without the packages, a run that needs the host starts itself again in CI's `host` image, as `dev.py` does (`containers.py`).
   - Tests: recorded JUnit reports for pass, assertion, another exception, set-up error and no test.
5. **Selection and `cover`.**
   - `run --changed [BASE]` takes the entries whose fault file, test file or `body` differs from the base, and those whose own text is new or changed. `DRIVELINK_FAULTS_BASE` names the
     base in CI, as for `dup`; else it is where the branch left `origin/main`, with uncommitted changes counted.
   - `run --all` takes all, `run FC-CORE-01 ...` the named ones. Without a choice it stops with a usage error.
   - `cover AREA` lists each behavior without an entry, each case that isn't broken down yet, and the `keep` parts apart. Exit code 1 if anything of the first two is left.
   - Tests: each reason that selects an entry, a change that selects none, a missing base, each result of `cover`.
6. **First entries.** Each is run and seen to hold before it is committed. The faults below are candidates, whose texts matched once on `24dbe39a`. If one doesn't hold, find out
   why before choosing another, and say so in the PR.

   | Entry | Fault | Test that must fail |
   |---|---|---|
   | IMU, PR-6 | `bno055/driver.cpp`: `m_bus.delayMs(19); m_mode = 0;` waits 5 ms | native, `IMU fake bus identity timing sample scales and complete publication` |
   | IMU, PR-7 | `mpu6050/driver.hpp`: `kResetWaitMs` is 10 | native, `mpu6050: start at 0x68 and 0x69: ...` |
   | S3-06 REVERT | `core.cpp`: `revert()` leaves the name | native, `Device name is live while armed, ...`, and vdev, `test_identity` |
   | S3-07 divider | `capture_service.cpp`: `++m_phase < m_divider` becomes `<=` | native, `Capture dividers, wraparound and irregular spacing` |
   | S3-07 trigger | `capture_service.cpp`: `trigger_total - 1U` loses its `- 1U` in the final index | native, `An early trigger keeps the shorter history and reports its index` |
   | S3-08 completion | `testgen_service.cpp`: `count >= s.active.repeat` becomes `>` | native, `Testgen completion holds the last emitted value and events fence restart` |

   - Don't name the four cases that fail on a busy PC (#439, #544).
   - `cases.yaml` lists the behaviors of S3-06, S3-07 and S3-08 from their bodies in `host/test/`, and their `keep` parts (the longest tick of S3-07 and the tick
     timing of S3-08 are the board's). The other cases of the areas core services, IMU, wire library and catalog, and S3-04 and S3-24, come in with
     `behaviors: null` for SIM9.
   - The two IMU entries stand for no case of today's PR suites, which only test an absent sensor: `covers` is empty, with that reason.
7. **CI and the validator.**
   - **Check `faults`** runs `faults.py run --changed`. Its inputs are the tool, the catalog and every file that an entry names. `checks.py` reads those names at import with the
     standard library alone, since the job `changes` has no PyYAML: a function of `faults.py` scans the lines, and `check` compares its result with the parsed file. If the scan
     fails, the check is selected.
   - **Job `faults`** in `ci.yml`: `host` image, `fetch-depth: 2`, base `HEAD^1`, also on drafts. It joins `CI_JOBS`, the image's jobs, and the `needs` of `ci-passed` and `release`. On a push to `main` it runs
     what that merge touched.
   - **Check `faults-all`** (`nightly=True`) runs `--all`. `faults.yml` calls it at 04:41 UTC, by hand, and on a PR that changes `faults.yml`, `tools/faults.py` or `tools/tests/test_faults.py`, with a limit of 60 min.
     `ci_result.py nightly-issue` keeps the issue, label `nightly-faults`. A PR posts nothing.
   - **Caches:** both restore the compiler cache of `native-tests`, and the dependencies of `host-linux-tests`, and save none. `test_workflows.py` gets an exception by name for that, like
     `READS_THE_DEPS_OF`. If the job takes longer than 9 min, more than the Windows host tests, tell the user the times before adding a cache.
   - `.vscode/tasks.json` and the tables of `docs/development.md` get the new checks.
   - Tests: `test_affected.py`: a file outside the catalog doesn't select the job, a named one does; `test_workflows.py` and `test_sanitizer_checks.py` know the new names.
8. **Docs.** `tools/faults/README.md`; a section in `docs/development.md` on the job, the nightly run and what to do when a fault survives; `docs/README.md`. The
   README also says what a proof doesn't show, and what a review asks of an entry: could this fault really happen, and does the test fail because of the behavior named?
9. **Proof in CI.** `ci:full` once. The PR shows the times of the job `faults` and of `faults.yml`. In a scratch commit that is taken back before the review, one entry with a harmless fault
   must turn the job red; the PR links that run.
10. **Review.** A subagent with a fresh context runs `/review-pr`; its findings are fixed (D-53). Then the PR stays a draft with the label `ci:affected` for Part 2.

## Part 2: the PC

With `/bench-run`, in a worktree on the user's Windows PC. No board, no wiring, no lock.

- **B0.** `python tools/doctor.py --for all`, then `python tools/faults.py check`.
- **B1.** One native entry: `python tools/faults.py run <the capture divider's ID>`. Pass: it holds. A second run is faster, because the copy is reused.
- **B2.** The entry with the vdev test: `python tools/faults.py run <the REVERT entry's ID>`. Pass: both tests hold, and no vdev, compiler or test process is left.
- **B3.** Start B2 again and press Ctrl+C while the fault is planted. Pass: `git status` shows nothing, no process is left, and the next run holds.
- Paths: the worktree's folder is long. If a path passes Windows' limit, the tool has to say so or use a shorter folder. Fix it in this PR.

## Beside SIM8

SIM8 ([PR 552](https://github.com/drivelinkorg/drivelink_v2/pull/552)) runs at the same time and took D-47 to D-50. Its plan says that the phase that merges second adds the kind `qemu` and SIM8's three
faults (storage, OTA, crash counter) as entries.

- **If SIM6 merges first,** nothing is left to do here.
- **If SIM8 has merged first,** take `main` in, then stop and ask the user: here, or in a phase of its own. The kind needs an ESP-IDF build in the copy and that container, which this plan and
  its size leave out.
- Both change `ci.yml`, `ci_affected.py`, `checks.py`, `docs/development.md`, `.vscode/tasks.json`, the decision index and the simulation plans. The second one merges `main` in and regenerates the index.

## Gate

The affected CI jobs, and `ci:full` once for the new job.

## Exit criteria

- Tests of the tool: a fault that survives, a build error, a text that matches twice, a test that fails without the fault, and a run that is cut off each give the right answer and leave the
  checkout untouched.
- A PR that touches no file of the catalog doesn't start the job. The exception is a change that selects every job (`.github/`, the validator): there the job ends without building anything.
- The nightly run's check takes at most 60 min, shown by the run of `faults.yml` on the PR.
- The two IMU entries, and at least one for each of S3-06, S3-07 and S3-08, hold in CI, one of them over vdev too.
- `faults.py cover core` names what is left for SIM9.
- No firmware source changed.
- Part 2 has passed.
- **Not provable before the merge:** the schedule and the issue. The PR says so, and the first night after the merge shows it.
