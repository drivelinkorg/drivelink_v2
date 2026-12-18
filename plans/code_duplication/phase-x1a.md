# Phase X1a — The tool and the PR gate

Builds the `dup` PR gate: jscpd 5.4.4 pinned and found on every platform,
`tools/dup.py` with its own baseline, the reports for agents and the user,
the `dup` validate check and its CI job, and the first baseline of
today's copies. Design: [design.md](design.md) §2–§7 and §12. Decisions:
D-1, D-3, D-6 to D-10, D-18 to D-23 in [decisions.md](decisions.md).
Agreed with the user on 2026-12-18.

## Starting

- Start only after the Plan PR
  ([#308](https://github.com/drivelinkorg/drivelink_v2/pull/308)) has
  merged. Branch `code_duplication-phase-x1a` from `origin/main`.
- First commit: set X1a's status row to `in progress`, run
  `python tools/phases.py sync code_duplication --write`, push, and open a
  **draft PR** into `main` with the description template of
  [docs/agent-workflow.md](../../docs/agent-workflow.md#pr-description),
  listing the steps below unticked, Part 1 then Part 2.
- Read: [workflow.md](workflow.md), design.md, the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md),
  `docs/development.md` (checks before a PR, toolchain locations, CI),
  `tools/validation/` (`config.py`, `checks.py`, `plans.py`,
  `ci_affected.py`, `workspace.py`, `toolchains.py`), `tools/doctor.py`,
  `tools/setup_linux.sh`, `.github/workflows/ci.yml` (the `hil-unit` job is
  the model for the new job), and the `CLAUDE.md` files on the path of
  every file you edit.

## The baseline format

`tools/dup/baseline.yaml` (D-18, D-23):

```yaml
version: 1
groups:
  - kind: renamed                  # exact | renamed
    tokens: 118                    # the largest pair's
    places:
      - {file: firmware/components/mod_motor/src/pwm_dir.cpp, lines: [20, 33]}
      - {file: firmware/components/mod_motor/src/quadrature.cpp, lines: [19, 41]}
      - {file: firmware/components/mod_servo/src/servo_pwm.cpp, lines: [30, 44]}
    keys:                          # SARIF partialFingerprints["jscpdCloneHash/v1"]
      - {key: 0f3a9c41d2b7e865, places: [0, 1]}
      - {key: 7b6be05c67f50450, places: [0, 2]}
    category: existing
    reason: ""                     # required for every category but existing
    # per-mcu-hot-path: measurement (or explicit reasoning)
    # temporary: issue (URL) and expires (a date or an event)
```

- Categories (design §6): `existing`, `per-mcu-hot-path`, `test-arrange`,
  `coincidental`, `independent-implementation`, `hardware-sequence`,
  `disproportionate-cost`, `temporary`.
- Groups come from jscpd's pairs: places with the same file and lines are
  one place, and a pair joins its two places (design §5).
- Paths are repo-relative with forward slashes. Places are sorted by file
  and lines, keys by key, and groups by their first place, so diffs stay
  small.
- Adjust field names if a later step finds a reason; record any change in
  the PR.

Matching, for the gate's kinds (exact, renamed), place by place:
1. A scanned place is known when it has an entry place's file and
   overlapping lines, or when one of its pairs has a key the entry holds
   (the pair's other place then moved).
2. All places known, keys and places unchanged, tokens ≤ the entry's:
   known.
3. All places known but a key, a range or a path changed, tokens ≤ the
   entry's: known, out of date (passes, reported).
4. Tokens above the entry's: grown (fails).
5. A place the entry doesn't hold, or a group no entry matches: new
   (fails).
6. An entry place nothing matches, or an entry no group matches: stale
   (fails).

## Part 1 — cloud session

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping.

1. **Facts.** Install the pin in a virtual environment and run jscpd
   on the repo with a draft config (design §3) and the JSON and SARIF
   reporters. Record in design §12, with the evidence:
   - whether the SARIF key survives a whitespace-only and a comment-only
     edit inside a copy (try on a scratch copy of two files);
   - that renamed copies get a SARIF key;
   - whether `formatsExts` maps `.qml` from the config file, and how noisy
     QML is (sample findings);
   - the gate's run time on the whole repo.

   If a fact breaks the design (for example, no SARIF key for renamed
   copies), stop and ask the user before going on. Tests: none (a
   recorded run).
2. **Minimum size.** Run the gate kinds at 30, 50 and 80 tokens (5 lines),
   and show the user the copy counts per component and five sample copies
   at each size. The user picks; record it as D-22 in decisions.md and in
   design §3. Tests: none.
3. **Tooling** (drivelink-tooling skill):
   - `jscpd==5.4.4` in `tools/requirements-dev.txt`;
   - a `dup` profile in `tools/setup_linux.sh` running
     `pipx install jscpd==5.4.4`, with `--check` support like the other
     profiles;
   - a `jscpd` item in `tools/validation/workspace.py`: `DRIVELINK_JSCPD`,
     then the worktree or machine config, then PATH and Python's scripts
     folder;
   - a doctor line that checks the version (`jscpd --version`), in the
     goals that run validation;
   - `docs/workspace.example.toml` and the toolchain table in
     `docs/development.md`.

   Tests: workspace resolution order and the doctor line (missing, wrong
   version, ok) in `tools/tests/`, following the existing workspace and
   doctor tests.
4. **`tools/dup/` files.**
   - `jscpd.json`: formats, `.qml` mapping, `mode: weak`,
     `ignoreIdentifiers: consistent`, the minimum size, the ignore list
     (design §3), reporters JSON and SARIF.
   - `components.yaml`: path prefixes to component names (design §3), and
     an empty `isolated:` list (pairs with reasons, passed as
     `skipIsolated`).
   - `README.md`: the commands, the files, the baseline format, the
     categories and their required fields.

   Tests: a test that every scanned tracked file falls in exactly one
   component.
5. **`tools/dup.py` core.**
   - Run jscpd for a level into `build/dup/<level>/`.
   - Join JSON duplicates with SARIF results by file pair and lines, then
     join the pairs into groups (D-23).
   - Tag components.
   - Match against the baseline (above).
   - `gate` exits 1 on new, grown or stale copies, printing each with both
     `file:lines` ranges and the command that fixes it.
   - `update` drops stale places (and entries left with fewer than two)
     and refreshes out-of-date ones (places, keys, tokens), keeping
     category and reason.
   - `accept <file:line>` adds a new copy with `--category`, `--reason` and
     the fields the category needs; it refuses `existing`.
   - `nightly` and `deep` are presets for X1b: the near-miss and semantic
     kinds, reported, never failing, listing expired `temporary` entries.
   - Python 3 and PyYAML only (the repo's tool dependencies).

   Tests (`tools/tests/dup/`, canned jscpd JSON and SARIF under a `data/`
   folder):
   - joining and component tags;
   - each matching outcome: known, out of date, grown, new, stale,
     including a renamed file and a removed copy in a group of three;
   - duplicate keys;
   - `update`;
   - `accept`, including its refusals;
   - the category field rules;
   - path normalisation from Windows-style paths.
6. **Reports** (design §7, D-21).
   - Agent text `dup-report.txt`: compact lines grouped by component,
     cross-component first, with state and category.
   - `dup-report.json`: every copy with kind, tokens, files, lines,
     components, cross-component flag, state and category.
   - `summary.md` for `$GITHUB_STEP_SUMMARY`: per component, the copies,
     the duplicated-line percentage, the `existing` count and the change
     against the baseline.
   - The SARIF passed through for upload.

   Tests: golden-file tests for the three outputs on the canned data.
7. **First baseline.** `tools/dup.py update --init` records today's copies
   as `existing`; it refuses to run when a baseline exists. Commit
   `baseline.yaml`. Put the first report (copies per component, the
   largest groups, the cross-component pairs) in the PR's Handoff. Tests:
   `--init` refusal.
8. **Validation and CI.**
   - A `dup` check in `tools/validation/checks.py` and `plans.py`:
     - inputs: every scanned path, `tools/dup.py`, `tools/dup/`,
       `tools/tests/dup/` and `tools/requirements-dev.txt`;
     - toolchain: the `jscpd` item;
     - steps: the `tools/tests/dup` tests, then the gate;
     - unavailable with the install command when jscpd is missing.
   - A `dup` entry in `ci_affected.CI_JOBS`.
   - A `dup` job in `.github/workflows/ci.yml`: `ubuntu-latest`,
     `setup-python`, `pip install -r tools/requirements-dev.txt`,
     `validate.py --only dup`, then `summary.md` to the job
     summary, the SARIF uploaded with `github/codeql-action/upload-sarif`
     (`security-events: write` on this job only) and the reports as an
     artifact.
   - An integration test running the real binary on a small fixture tree
     (one exact copy, one renamed copy, one baseline entry), run by the
     check; skipped with the install hint only where jscpd is missing
     outside CI.

   Tests: the integration test; check selection in the existing
   `tools/tests/validate_tests/` (that `--affected` picks `dup` for a code
   change and not for a docs-only one).
9. **Docs.** In `docs/development.md`: the `dup` row in the checks table,
   the CI job, the commands, how the baseline changes, and the
   acceptable-duplication policy (design §6, with the categories' required
   fields). Add the `dup` profile to the Linux setup docs. Tests: `gen`
   (the docs links).

Run `python tools/validate.py --only dup` while iterating, and
`python tools/validate.py affected` before pushing (Linux).

## Part 2 — the user's PC (Windows)

- **B1.** `python -m pip install -r tools/requirements-dev.txt` and
  `python tools/doctor.py --for all`: jscpd found at 5.4.4.
- **B2.** `python tools/validate.py --only dup` once on Windows. The check
  passes, and the gate's matching on Windows gives the same result as
  Linux. `tools/dup.py update` makes no change to `baseline.yaml`, so the
  paths and keys are identical.
- **B3.** `sh tools/setup_linux.sh dup` in WSL, then
  `python3 tools/doctor.py --for all` there.
- **B4.** Proof of the gate on Windows: copy a function into a second file
  and the gate fails, naming both places. Edit a comment inside a known
  copy and it passes as out of date. Delete one side of a known copy and
  it fails as stale until `update`. Revert the scratch changes.

The PR stays a draft until Part 2 is done. Record the results in the PR's
Validation section.

## Gate

- `ci:full` on the PR: a new check, a new CI job, and setup changes.
- The one-time Windows run in Part 2 (B2).
- No bench.

## Exit criteria

- `dup` passes on the branch with the first baseline, locally (Linux and
  Windows) and in CI. The SARIF upload and the job summary appear on the
  PR.
- The gate fails on a new or grown copy and on a stale entry, and passes
  an out-of-date one (B4 and the tests).
- `baseline.yaml` is identical whether `update` runs on Windows or Linux.
- design §12's X1a open facts are answered, D-22 is recorded, and the PR
  Handoff holds the first report for X1b and X2.

## Size

About 2000 changed lines (`dup.py` and tests about 1300, tooling about
200, CI and validation about 150, docs about 250), plus the
`baseline.yaml` data. One phase. Ratings: D 6, I 9.
