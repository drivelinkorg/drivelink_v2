# Parts of the hardware test runner

`tools/hil.py` is the command and the run of one main, alone or with an aux: lock, preflight, build,
flash, tests, restore. Its parts are here. `tools/hil/` can't be the name: the
package would hide `hil.py`.

| Module | Holds |
|---|---|
| `selection` | Targets, groups, case IDs, and why a selected case doesn't run on this bench |
| `changed` | From changed paths to cases (`--changed`) |
| `areas` | The [areas of the code](#code-areas): the reader of `areas.toml`, and the mains whose builds read a path |
| `free` | Which changed paths [need no hardware test](#free-areas) |
| `cmake_names` | A build file as words, for `free` |
| `full_bench` | When a [full bench run on main](../../docs/bench.md#full-bench-run-on-main) is due, and its row in the hardware log. Needs git alone |
| `uses` | Which cases use a test file, from the imports and script names in the source |
| `history` | What the kept runs say about each case |
| `listing` | The groups and cases with their last pass and usual time (`list`) |
| `events` | What a run tells its client, the client's answers, and the stop |
| `child` | A child process that is followed, answered, stopped, and killed if it must be |
| `session` | One pytest session as events, and as the results of its cases |
| `pair` | The aux in a run of a [pair](../../docs/bench.md#runs-of-a-main-with-an-aux): its lock, image, recovery record and recovery |
| `wiring` | `confirm`, and the wiring question of a run |

## Code areas

`areas.toml` says which cases a changed path needs (hw_tests/D-79). The CI path map
([checks.py](../validation/checks.py)) says which main it concerns. The first area that holds a path wins, so
put a narrow area before the folder around it.

| Key of an `[[area]]` | Holds |
|---|---|
| `name`, `about` | The name in the report, and what the area is |
| `cases` | IDs of [coverage.toml](../../host/test/hil/coverage.toml), wired cases included. Each main runs those it has. An area whose cases all run on a pair names its `by_hand` checks and the pairs: `--changed` selects for the mains |
| `reason` | Why there are none, in place of `cases` |
| `portable`, `platform` | Paths: code that the native tests and vdev also run, and code of one platform, target or board. A `platform` folder inside a `portable` one, such as `backend/freertos/`, is platform |
| `boards` | The only mains it concerns, where the CI map is coarser |
| `by_hand` | Checks of [other_checks.toml](../../host/test/hil/other_checks.toml) to name in the report, by their `path` |
| `every_main` | `true` for code that concerns every main, whatever a build reads: the shared harness (hw_tests/D-78) and the fixture |
| `safety` | `true` for boot, update or safety code. It can never be free |
| `free` | `{ since, pr, proofs }`: its portable code needs [no hardware test](#free-areas) in a PR. Without the key it does |

At the top, `ignored` holds paths that never need a hardware test. Changes to paths in `generic` repeat the
selected cases marked `generic` on [the generic S3 image](../../docs/bench.md#s3-images). `[startup]` names
the case that each main runs with every change of its firmware.

- **A new firmware file** in no area fails `test_hil_areas.py` (the `gen` check). Until it has one, it selects
  every unwired case of its main. Add it to the area whose cases would show that it broke.
- **A path in `firmware/` that no build reads** and no area holds selects them on both mains.
- **A new area** names the cheapest cases that would fail with its code. Code that only a wired case shows
  names that case too: the run reports it as not run without a [wiring confirmation](../../docs/bench.md#wiring-confirmation).
- **A new or renamed ID** goes into each area whose code it checks. `test_areas.py` fails for an ID that no area
  reaches or that no case has.
- **Check that a case really runs the code** on that main. Pinless conformance, for one, creates only the mocks and
  the cascade. A main without such a case reports the file as not covered.
- **A test file** needs no line. `uses` finds its cases, through helpers and script names too. A name that it can't
  work out counts as every file, so write script names in full.

## Free areas

An area with the key `free` runs no hardware test for a change of its portable code
([the rule](../../docs/development.md#when-a-pr-needs-a-bench-run)). `list --changed` prints each free path with the reason.

```toml
free = { since = 2027-01-05, pr = 594, proofs = ["tools/faults/catalog/core.yaml"] }
```

`since` is the day of the user's yes, `pr` the PR that holds it, and `proofs` are the files
of the [fault catalog](../faults/README.md) whose entries stand in for the bench.

- **Both sides must agree:** a path is free only if the table where the branch began, that of the base branch now
  and that of the branch say so (simulation/D-93). An area that went back on `main` keeps the run on every branch.
- **`diag_codes.yaml` and its header** are free unless a code that disarms or blocks arming is new, gone or
  different.
- **A `CMakeLists.txt`** is free if it is the same on both sides once the names of free code are taken out
  (simulation/D-91). A name that can't be resolved or that moved keeps the run. So does a name in a loader's target
  or in the build file of a component with safety code.
- **A new file** in a folder of a free area is free at once. If it holds boot, update or safety code, put it into a
  `safety` area in the same PR. The review looks for that.
- **To free an area,** the user says yes, no full bench run is due, and `python tools/faults.py cover "<area>"` shows no
  open behavior. `faults.py check` fails when a free area loses a proof (simulation/D-96).
- **Kept on the bench by decision:** "Servo" and "OS layer" have hardly any code that could be free, and their cases mostly measure the
  board (simulation/D-98). "Key-value stores" waits for the causes of issues 319 and 435 (simulation/D-99). The pin tables of the two mains are generated,
  and a wrong pin shows only on the chip (simulation/D-101). "Host link" has two behaviors that no software test shows, and the bus modules hold
  the ROM recovery of the auxes (simulation/D-102).
- **To take it back,** remove the key ([after a defect](../../docs/bench.md#full-bench-run-on-main)).

The child's side of `events` and `child` is `host/test/bench/runner.py`.

The commands are in [the development guide](../../docs/development.md#automated-bench-runs),
the cases and their groups in [the harness README](../../host/test/hil/README.md).

Tests: `python -m unittest discover -s tools/tests/hil` and `tools/tests/test_hil_child.py`, without a board.
