# T4 — Board adapter, capabilities and coverage ledger

[Roadmap](roadmap.md#t4--board-adapter) · Design [§3](design.md#3-board-adapters),
[§13](design.md#13-coverage-ledger) · Decisions D-21, D-64 to D-66. Finding HWT-02.

## Steps

1. **Ledger from today's markers.** `host/test/hil/coverage.toml` lists each checklist ID with
   its targets (`vdev`, `esp32s3`, `h723`) and the number of cases on each. A board that lacks a
   shared ID has a gap entry: the phase that closes it, and the ID that covers the behavior
   until then, if there is one. An ID or target that vanishes moves to `retired` with a reason.
   The five vdev-only cases get an ID. `hil.py ledger` prints the parity table and `--write`
   updates the counts; it never drops a row by itself.
   Tests: the ledger equals the collected cases; a lost ID, target or case fails, and so does a
   retired row without a reason.
2. **Adapter.** `host/test/bench/boards.py`: one class for the S3 and one for the H723, with the
   device object, expected identity, images, pin pools, limits, stack baseline, lock variable,
   capabilities, and the build, flash, restore and recovery choices of the runner.
   Tests: `host/test/bench/tests/test_boards.py`.
3. **Markers and `conftest.py`.** `boards=` goes. `needs=` takes equipment tags and capabilities;
   an unknown name is refused. `pool=` names a pool of the adapter. A case runs on a board that
   has its capabilities, unless the ledger has a gap for it.
   Tests: a made-up third board gets every shared case; no case file names a board kind
   outside capability cases; the ledger is the same as after step 1.
4. **Runner.** `tools/hil.py` asks the adapter where it compares board kinds or file names
   today, except the changed-path rules (T10) and the scheduled parts (T6).
   Tests: `tools/tests/hil/`, with no assertion changed.
5. **Raw smokes.** The scripts of `firmware/test/uart_comm/` that run on the main firmware take
   the baud rate and the expected identity as arguments, which the cases fill from the adapter.
   Tests: offline, with a fake port.
6. **Docs.** READMEs of the harness and the bench library, `docs/bench.md`, `design.md`, notes
   for T3 and T5.

No case is added to a board and no suite name changes. ST-Link stays with T3; the PR that
merges second fits both together.

## Gate

The affected CI jobs; no `ci:full`.

## Bench

Each run once with the code of `main` and once with the new code. The firmware sources are the
same; the embedded version string differs.

- **B1, S3, nothing wired:** `bare-bench`.
- **B2, H723:** `bare`. The fixture harness is wired, so ask the user before each run.
- **B3, H723 with the fixture:** `recovery`. Ask the user before each run.

## Exit criteria

- The offline harness and runner tests pass with no assertion changed.
- The ledger of step 1 equals the one after step 3, and it names every gap.
- No case file names a board kind outside capability cases.
- Both boards give the same verdict for the same cases with the old and the new code.
