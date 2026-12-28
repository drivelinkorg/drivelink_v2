# Parts of the hardware test runner

`tools/hil.py` is the command and the run of one board: lock, preflight, build,
flash, tests, restore. Its parts are here. `tools/hil/` can't be the name: the
package would hide `hil.py`.

| Module | Holds |
|---|---|
| `selection` | Targets, groups, case IDs, and why a selected case doesn't run on this bench |
| `changed` | The rules from changed paths to cases (`--changed`) |
| `history` | What the kept runs say about each case |
| `listing` | The groups and cases with their last pass and usual time (`list`) |
| `events` | What a run tells its client, the client's answers, and the stop |
| `child` | A child process that is followed, answered, stopped, and killed if it must be |
| `session` | One pytest session as events, and as the results of its cases |
| `wiring` | `confirm`, and the wiring question of a run |

The child's side of `events` and `child` is `host/test/bench/runner.py`.

The commands are in [the development guide](../../docs/development.md#automated-bench-runs),
the cases and their groups in [the harness README](../../host/test/hil/README.md).

Tests: `python -m unittest discover -s tools/tests/hil` and `tools/tests/test_hil_child.py`, without a board.
