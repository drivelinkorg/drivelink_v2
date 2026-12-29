# Parts of the hardware test runner

`tools/hil.py` is the command and the run of one board: lock, preflight, build,
flash, tests, restore. Its parts are here. `tools/hil/` can't be the name: the
package would hide `hil.py`.

| Module | Holds |
|---|---|
| `selection` | Targets, groups, case IDs, and why a selected case doesn't run on this bench |
| `changed` | From changed paths to cases (`--changed`) |
| `areas` | The [areas of the code](#code-areas): the reader of `areas.toml`, and the mains whose builds read a path |
| `uses` | Which cases use a test file, from the imports and script names in the source |
| `history` | What the kept runs say about each case |
| `listing` | The groups and cases with their last pass and usual time (`list`) |
| `events` | What a run tells its client, the client's answers, and the stop |
| `child` | A child process that is followed, answered, stopped, and killed if it must be |
| `session` | One pytest session as events, and as the results of its cases |
| `wiring` | `confirm`, and the wiring question of a run |

## Code areas

`areas.toml` says which cases a changed path needs (hw_tests/D-79). The CI path map
([checks.py](../validation/checks.py)) says which main it concerns. The first area that holds a path wins, so
put a narrow area before the folder around it.

| Key of an `[[area]]` | Holds |
|---|---|
| `name`, `about` | The name in the report, and what the area is |
| `cases` | IDs of [coverage.toml](../../host/test/hil/coverage.toml), wired cases included. Each main runs those it has |
| `reason` | Why there are none, in place of `cases` |
| `portable`, `platform` | Paths: code that the native tests and vdev also run, and code of one platform, target or board. A `platform` folder inside a `portable` one, such as `backend/freertos/`, is platform |
| `boards` | The only mains it concerns, where the CI map is coarser |
| `by_hand` | Checks of [other_checks.toml](../../host/test/hil/other_checks.toml) to name in the report, by their `path` |
| `every_main` | `true` for code that concerns every main, whatever a build reads: the shared harness (hw_tests/D-78) and the fixture |

At the top, `ignored` holds paths that never need a hardware test. Changes to paths in `generic` repeat the
selected cases marked `generic` on [the generic S3 image](../../docs/bench.md#s3-images). `[startup]` names
the case that each main runs with every change of its firmware.

- **A new firmware file** in no area fails `test_hil_areas.py` (the `gen` check). Until it has one, it selects
  every unwired case of its main. Add it to the area whose cases would show that it broke.
- **A new area** names the cheapest cases that would fail with its code. Code that only a wired case shows
  names that case too: the run reports it as not run without a [wiring confirmation](../../docs/bench.md#wiring-confirmation).
- **A new or renamed ID** goes into each area whose code it checks. `test_areas.py` fails for an ID that no area
  reaches or that no case has.
- **Check that a case really runs the code** on that main. Pinless conformance, for one, creates only the mocks and
  the cascade. A main without such a case reports the file as not covered.
- **A test file** needs no line. `uses` finds its cases, through helpers and script names too. A name that it can't
  work out counts as every file, so write script names in full.

The child's side of `events` and `child` is `host/test/bench/runner.py`.

The commands are in [the development guide](../../docs/development.md#automated-bench-runs),
the cases and their groups in [the harness README](../../host/test/hil/README.md).

Tests: `python -m unittest discover -s tools/tests/hil` and `tools/tests/test_hil_child.py`, without a board.
