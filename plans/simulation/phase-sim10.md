# SIM10 — The new bench rule

[Roadmap](roadmap.md#sim10--the-new-bench-rule) · Design [§11](design.md#11-the-new-bench-rule), [§12](design.md#12-full-bench-run-on-main) · Decisions D-24 to D-26, D-38, D-40 to D-43, D-91 to D-96

**Two parts.** Part 1 is code and wording, checked by CI. Part 2 is the first full bench run, on the bench PC with `/bench-run`.
The four areas are marked free only in Part 2. **No firmware source changes.**

**Size:** 1,700 to 2,200 changed lines (*estimate*), one PR. D 6, I 10.

## What is there (2026-12-30, `17f8ccdf`)

- T10a's table knows every firmware file. A prototype over the audit's PRs frees 316, 324 and 389, as scenario A does, and also 335. PR 389 needs
  the comparison of the flags and the names in a build file.
- Each file of the audit's safety list lies in a safety area of the table, but `sdkconfig*` ("S3 settings") and `core_os_idf.cpp` ("S3 memory").
- "Changes a file of an image and adds no row to the hardware log" agrees with the audit's record on 49 of the 52 PRs whose merge is in the history of `main`.
  304, 475 and 500 differ.

## Part 1: steps

### 1. The table

- An area gets `free = { since, pr, proofs }`: the date, the PR of the user's yes and the catalog files. Without the key it is on the bench. Going back is deleting it.
- `safety = true` marks the areas of the boot, update and safety list, with "S3 settings" and "S3 memory". The reader refuses `free` there.
- **Tests:** the reader; each file of the audit's list is in a safety area.

### 2. The verdict for a path

A module of `tools/hilrun/` says for each changed path whether it is free, and why. A path is free if the table of the base **and** that of the PR
say so (D-93), and it is one of these:

- a source or definition file in `portable` of a free area. Build files and Kconfig aren't;
- `protocol/defs/diag_codes.yaml` and its header, if no `disarms` or `blocks_arm` flag is new, gone or different and the generator is unchanged. They then count as "Wire library";
- an existing build file of a component or target in which only names of free code changed, compared word by word (D-91). A name is a source file or a component, in a list
  of sources, libraries or required components, or in `add_subdirectory`. What can't be resolved keeps the run.

- **Tests:** these keep the run: a safety file, a platform file, an option in a build file, `watchdog.cpp` taken out of the H723's build file, a new build file, a
  Kconfig, a changed `disarms` flag, a file of the FreeRTOS kernel, an unknown path, a moved safety name, a keyword, an area that only the PR frees. A new description
  in `diag_codes.yaml` doesn't.

### 3. The selection

- `--changed` selects no case for a free path, also not on `generic`, and prints the free paths with their reason. The JSON has them too.
- A path in a firmware folder that no area knows selects every unwired case, also if no build reads it.
- **Tests:** `test_changed.py`, `test_list.py`.

### 4. The proofs behind a free area

- `cases.yaml` names each case's checklist ID, and `faults.py` takes the areas from the table (note of SIM6).
- `faults.py check` fails if a case of a free area isn't broken down, or has a behavior without an entry.
- **Tests:** `test_faults.py`; the IDs agree with the pytest cases.

### 5. The full bench run

- `tools/full_bench.py`: `status` counts and says "due" or "not due" (D-40). `record` checks the reports of both mains and writes the row.
- **The count** (D-92): merges on `main` since the commit of the last full run that change a file of a main or aux image and add no row to the hardware log.
- **`record`** refuses a report that isn't `everything`, isn't on a clean commit of `main`, differs in its commit from the other, or has a case that didn't pass, deferred ones included.
- `hil.py list` shows the count.
- **Tests:** with a full run, without one, with a failed one; the 10th PR; the 14th day with and without a PR.

### 6. The nightly issue

- A workflow rewrites one open issue with the count, the PRs and "due" or "not due". When it becomes due, it comments once, since an edit notifies nobody (D-95).
- A PR that changes the workflow or the tool prints the text and posts nothing.
- **Tests:** the text, and one comment for each time it becomes due.

### 7. The wording

- Root `CLAUDE.md` ("Hardware checks" and the line under "What a session runs"), `docs/development.md`, `docs/agent-workflow.md`, `docs/bench.md` with the procedure of the full bench run and
  what follows an escaped defect (D-41), the skills `/phase`, `/bench-run`, `/change` and `/review-pr`, `tools/hilrun/README.md`, `tools/faults/README.md`.
- **Tests:** the `docs` check.

### 8. The trial over the baseline

- The verdict for each of the audit's 53 PRs with the four areas free, against scenario A. The PR gets the table with a reason for each difference. The script isn't merged.

## Part 2: bench steps

| Step | What | Pass |
|---|---|---|
| B0 | H723 and fixture connected. `C:/hil/bench.local.toml` replaced by the new layout of `bench.t9a.toml`, the old one kept. The user's yes to the harness | `doctor.py --for bench` and `status --all` read both mains and the fixture |
| B1 | `run s3 everything` and `run h723 everything`, on one clean commit of `main` in a worktree of its own (about 75 min) | Every case passed, a rerun as the runner allows it included |
| B2 | `run all --changed` on the PR, which changes the runner (about 10 min) | Pass |
| B3 | `full_bench.py record`. The user's yes for each of the four areas, with what the area gives up (`faults.py cover`). Then `free` for those | `record` writes the row, which `status` names once it is on `main`. `faults.py check` passes |

- **No main and aux pair runs** (D-94). The row says so.
- **If a case fails in B1,** the run isn't a full one (design §12): find the cause first. No area gets free until the case has passed on a later commit of `main`.
- The raw smokes and S3-20 run on a board for the first time since SIM9 changed them.

## Gate and exit criteria

- Affected CI jobs, no `ci:full`.
- The acceptance list of the roadmap holds.
- The full bench run has passed, its row is in the log, and the areas that the user agreed to are free.
