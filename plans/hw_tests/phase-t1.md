# T1 — Lock fix and bench rules

[Roadmap](roadmap.md#t1--lock-fix-and-bench-rules) · Decisions D-1 to D-3, D-13, D-14, D-51,
D-54 to D-56. Fixes issues #511, #437, #494 and #433.

## Steps

1. **Locks in `aux_hil_bench.py`.** One helper for a run and for `--restore`: the lock of the
   selected main, a check of that main's recovery record, then `aux-peer` and, with an F411
   aux, the F411's own lock. The script releases the F411's lock only while one of its own
   prompts asks for a flash, and takes it again after it (D-54). `bare` takes the main's lock
   only. `agent` and `ros` keep the lock of the WSL lend.
   Tests: `host/test/test_aux_hil_bench.py`, with real lock files.
   - A run and `--restore` with the H723 hold `bench-h723.lock` and leave `bench.lock` free.
   - A pending record of the selected main refuses both; one of the other main doesn't.
   - `bench-f411.lock` is held, free at a flash prompt, and held again. When another process
     has taken it by then, the run fails and the layout is restored.
2. **Locks in `aux_bus_bench.py` and the recovery hint.** A run takes the selected main's lock
   and refuses a pending record. `--restore` takes the lock and works with a pending record
   (D-55). The hint names `--main h723` with the inventory and board of the run, and needs no
   resolved port.
   Tests: `host/test/test_aux_bus_bench.py`, `host/test/bench/tests/test_layout.py`.
3. **Configured inventory.** `aux_bus_bench.py`, `aux_hil_bench.py`, `h723_uart_bench.py` and
   `pin_drive_bench.py` use `workspace.inventory_path()` when `--inventory` is left out.
   Tests: one for each script.
4. **Bench rules.** `docs/bench.md`, the root `CLAUDE.md`, `docs/agent-workflow.md`, the
   `/bench-run` and `/phase` skills, and the READMEs of `host/test/hil` and `host/test/bench`.
   They say what needs no question, what an agent asks each time and what is never done. Until
   T9a an agent asks before every wired run, the S3 fixture included (D-56).

## Gate

The affected CI jobs (`hil-unit`, host tests, docs); no `ci:full`. The PR shows that the new
lock tests fail on the old code, for a run and for `--restore`.

## Bench

None.

## Exit criteria

- The four issues are fixed.
- No hardware case changes, moves or goes.
- No text in the repository still asks before a flash of a wired board or allows a write of
  option bytes, apart from frozen logs and the audit.
