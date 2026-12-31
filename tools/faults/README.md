# Fault catalog (`tools/faults.py`)

Faults planted on purpose, each with the software tests that must notice it. An entry that holds shows
that these tests fail when the behavior they guard is broken. Such proofs let a hardware case leave the bench part of a pull request
(simulation/D-5, simulation/D-36). The design is in
[plans/simulation/design.md](../../plans/simulation/design.md#10-fault-catalog).

## Commands

```text
python tools/faults.py check                 # every entry is complete and its old text matches once
python tools/faults.py run FC-CORE-02        # plant this fault and run its tests; several IDs are fine
python tools/faults.py run --changed [BASE]  # the entries that the change since BASE touches
python tools/faults.py run --all             # the whole catalog
python tools/faults.py cover "Core services" # the behaviors of an area's hardware cases without an entry; exit code 1 if any is left
```

## Files

| File | Holds |
|---|---|
| `catalog/<area>.yaml` | The entries of an area |
| `cases.yaml` | The hardware cases: checklist ID, behaviors and what stays on hardware |

The tests are in `tools/tests/test_faults.py`.

## An entry

```yaml
area: core                       # the file's name, and an area of cases.yaml
entries:
  - id: FC-CORE-01
    behavior: REVERT brings back the saved device name.
    fault:
      file: firmware/components/core/src/core.cpp
      old: |-                    # matches once in the file
        m_name = cfg.name;
            if (!m_pending.active()) {
      new: |-
        if (!m_pending.active()) {
    tests:                       # every one of them must fail
      - runs: native
        file: firmware/test/native/tests/test_core_persistence.cpp
        case: Device name is live while armed, SAVE persists, REVERT restores and reset clears
      - runs: vdev
        file: host/test/hil/test_identity.py
        case: test_identity
        body: [host/test/identity_smoke.py]
    covers: [S3-06/revert]
    history: none
    history_reason: No defect of REVERT is recorded.
```

| Field | Rule |
|---|---|
| `id` | `FC-<AREA>-<number>`, unique. A deleted entry's number is not used again |
| `fault.file` | C or C++ code that a board runs, under `firmware/components`, `firmware/platforms`, `firmware/targets`, `aux_controller`, `protocol`, `hwcaps` or `vendor/xio_fusion`. Tests, native backends, simulations, mocks and generated files are refused |
| `fault.old`, `fault.new` | The old text matches once, whatever the file's line ends are |
| `tests[].runs` | `native`, `aux-native` or `host` (a doctest case), or `vdev` (a pytest case of the HIL suite on vdev) |
| `tests[].case` | The whole name. The file defines it once, so a renamed test fails in `check` |
| `tests[].body` | For a pytest case, the files with its steps: a change to one runs the entry |
| `fails_by` | How the tests fail: `assertion` (when left out), `crash`, `timeout` or `build`. All but the first need a `fails_reason` |
| `covers` | Behaviors of `cases.yaml` as `<case>/<behavior>`. An empty list needs a `covers_reason` |
| `history` | Past defects of the behavior, each with `defect` (a sentence) and the number of its `issue` or `pr`. Or `none`, with a `history_reason`. The text stands on its own: folders under `plans/` are deleted one day |

Write `file:` and `body: [...]` on one line each and without quotes. CI reads the names from the lines, because the job that
selects the others has no PyYAML. `check` compares them with the parsed file.

**Try a new fault once against its hardware case** on vdev, where the case runs there, before `covers` names it. Often the case passes: a second barrier
hides the fault, the host library refuses first, or the case asks only for an answer. Then take another fault, make the case stricter, or leave
`covers` empty with the reason. A case that can't even start with the fault shows nothing about the behavior.

## The case table

Each case of `cases.yaml` has its `id` in [coverage.toml](../../host/test/hil/coverage.toml), its pytest `node` (or a list of them, for an ID with several tests), its `behaviors` (a short name and a sentence each) and
`keep`: what stays on hardware, and why. `behaviors: null` says that nobody has gone through the case yet, and counts
as open (simulation/D-52). `behaviors: {}` says that the whole case stays on hardware, and needs a `keep`.

[The area table](../hilrun/README.md#code-areas) says which cases a change of an area needs, and `cover` takes the name of an area
there. `check` fails while an area is marked `free` and one of its cases isn't in `cases.yaml`, isn't broken down, or has a behavior
without an entry (simulation/D-96). S3-01, which shows that the S3 starts, counts for every area.

## What a change touches

`run --changed` takes the entries whose fault file, test file or `body` differs from the base, and those whose own text is
new or changed (a comment or the layout of the file doesn't count). Uncommitted and new files count. The base is `BASE`, else
`DRIVELINK_FAULTS_BASE`, else the commit where the branch left `origin/main`.

A test can also change through a file that no entry names, such as a fake or a set-up header. The nightly run of the
whole catalog finds that.

## The copy

A fault is never planted in the checkout. `build/faults/tree/` gets the files of the working tree: tracked ones as they
are now, and new ones that git doesn't ignore, without symlinks. The next run compares contents and writes only what differs, so builds stay
incremental, and a fault that a cut-off run left there is taken back first. A lock refuses a second run in the
same checkout. Deleting `build/faults/` costs only the next build.

## Results

A run configures the builds of its tests in the copy, builds the needed programs and runs each named test without a fault. Then, for
each entry: plant, build, run the named tests, take back. The verdict comes from the test's own report, never from the
exit code alone, and exactly the named case must have run.

| Outcome | When |
|---|---|
| `held` | The fault makes every named test fail the way the entry says |
| `survived` | A named test still passes |
| `no effect` | The test's programs are byte for byte those without the fault: it isn't compiled into them |
| `wrong failure` | A crash, an exception, a timeout or a build error that the entry doesn't name, or an assertion where it names another way |
| `bad test` | The named test fails, or doesn't run, without the fault. The entries that need it don't run |

- **Exit codes:** 0 every entry held, 1 one didn't, 2 the tool couldn't judge (the catalog, the toolchain, a configure
  step, or a build without a fault, or an error in the tool), 130 Ctrl+C.
- **Output:** a line for each entry, with the failing output of one that didn't hold; `build/faults/report.json`; in a GitHub job
  also a table in its summary.
- **Time limits:** a build gets 40 min, a doctest case 2 min, a case on vdev 5 min. A timeout, Ctrl+C or a closed terminal ends every process
  that the command started.
- **`host` and `vdev`** build the host without the GUI, only when a chosen entry needs it. A case on vdev starts as CTest starts its file,
  narrowed to the case, on vdev's default board. Its failure counts as an assertion if the traceback ends in an `AssertionError`, or in a `CliError` that says that the
  device accepted what it should refuse, or the other way round. A lost connection, a timeout and an error in the set-up don't
  count, also when the fault is their cause: then a native test has to show it. On Linux without the host's packages the run starts itself again in [CI's image](../../docs/cloud.md#cis-images),
  with a copy of its own.
- **Commands and caches** are those of the checks `native` and `aux-native` (`tools/validation/plans.py`), with the folders moved
  into the copy. The compiler cache finds what the checkout has built.

## CI

The job `faults` runs `run --changed` on a pull request and on `main`, and `.github/workflows/faults.yml` runs `run --all`
each night. What selects them and what to do when an entry is red:
[development.md](../../docs/development.md#planted-faults-toolsfaultspy).

## What a proof doesn't show

- An entry shows that its tests notice **this one** fault. Another fault of the same behavior can still pass unseen, so
  a behavior that can break in several ways needs an entry for each.
- It says nothing about what only a board has: real timing, wiring, flash, interrupts and the vendor's drivers. That is the
  `keep` part of a case, which stays on the bench.
- The tests run against fakes and simulations. Whether those behave like the hardware is shown by the comparisons of
  [the design](../../plans/simulation/design.md), not here.
- `held` was true for the code of that run. The nightly run finds the entries that lost their hold since.
- The builds are those of the PC. What only a build for the chip refuses, such as a stack frame over 1,024 bytes, can't
  be an entry; the firmware jobs show it.

## Writing an entry

- **A `.cpp` file, if the behavior allows it.** Such a fault builds in 3 to 6 s. One in a header that most files include,
  such as `identity_codec.hpp`, takes 70 to 80 s, and the job has 20 min.
- **The builds have `-Werror`.** A fault that leaves a parameter or a variable unused fails the build, which is a
  `wrong failure`. Turn the condition around instead of taking it out.
- **A race needs a test that counts.** A test that tries again until it works hides the defect. Run the two sides against each other
  many times and limit the failures (FC-CORE-66).
- **A raw smoke counts by its own verdict.** The case fails with an assertion only if the script ended in an `AssertionError`
  (`run_uart_comm_script`), and its message is what the run shows.
- **A mock can hide a fault** by doing the same thing itself. The mock actuator goes to 0 on a disarm, so the core's own part
  needs another test (FC-SAFETY-09).
- **A fault that no test notices** is a missing test: write it in the same change.

## Reviewing an entry

1. **Could this fault really happen?** It is a slip that someone could write and a review could miss, or a defect that
   there once was: a wrong bound, a lost line, a wait that is too short. Deleting a function or returning at once
   proves little, because any test notices that.
2. **Does the test fail because of the behavior named?** Read the assertion in the run's output (`Seen` in the job's table).
   It has to check that behavior, not something that broke on the way.
   Would the hardware case in `covers` notice this fault too? Try it once with that case as a `vdev` test.
3. **Do `covers` and the behavior say the same?** An entry for part of a behavior needs that behavior split in `cases.yaml`.
4. **Is the reason good** where the entry has one: `fails_reason`, `covers_reason`, `history_reason`?
