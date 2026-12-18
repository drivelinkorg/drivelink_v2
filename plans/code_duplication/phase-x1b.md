# Phase X1b — Scheduled runs, tracking issue, MCP and skills

Builds everything around the PR gate that X1a made: the nightly and deep
levels run for real and tuned, `.github/workflows/dup.yml` with the tracking
issue, the jscpd MCP server and passthrough for agents, and jscpd's five
agent skills adapted to this repo. Design: [design.md](design.md) §4 and
§7–§9 and §12. Decisions: D-3, D-6, D-10 to D-13, D-24 to D-28 in
[decisions.md](decisions.md). Agreed with the user on 2026-12-18.

## Starting

- The plan commit is already on branch `code_duplication-phase-x1b` (from
  `main` after X1a's
  [#309](https://github.com/drivelinkorg/drivelink_v2/pull/309)), and the
  branch has its draft PR with the steps below unticked. Continue on that
  branch and PR; sync it with `origin/main` first if `main` has moved.
- Read: [workflow.md](workflow.md), design.md, X1a's PR description (its
  Handoff), [tools/dup/README.md](../../tools/dup/README.md), `tools/dup.py`
  and `tools/tests/dup/`, the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md),
  `docs/development.md` (the duplication gate section, CI),
  `docs/agent-workflow.md`, `.claude/skills/review-pr/SKILL.md`,
  `.github/workflows/ci.yml` (the `dup` job) and `docs.yml` (a workflow
  with path-filtered PR triggers), `vendor/` (how vendored licences are
  kept), and the `CLAUDE.md` files on the path of every file you edit.

## Part 1 — cloud session

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping.

1. **Facts.** Install the pin in a virtual environment. Record in design
   §12, with the evidence:
   - the run time and peak memory of `python tools/dup.py nightly` and of a
     deep run with an empty `JSCPD_CACHE_DIR` (download and embedding timed
     apart) on the whole repo, with the machine's core count;
   - how `similar` and `semantic` copies appear in jscpd's JSON and SARIF
     output (rule ids, `kind`, `similarity`/`method`, whether they carry a
     `jscpdCloneHash/v1` key) and what `tools/dup.py` does with them today;
   - what `--history` writes, and where;
   - whether `jscpd --mcp` honours `--config` and `--kind`;
   - which project-level MCP files Codex and Antigravity read, from their
     own documentation.

   If the cloud session can't download the model, push step 4's workflow
   early and take the deep facts from its run on the PR. Stop and ask the
   user if a deep run with an empty cache takes over 45 minutes (D-28), or
   if a fact breaks the design. Tests: none (a recorded run).
2. **Tuning.** Run the nightly level at `maxGapLines` 1, 2 and 4 and
   `similarity` 0.7, 0.8 and 0.9 (or the nearest settings step 1 shows to
   matter), and the deep level at jscpd's default semantic threshold and
   one stricter one. Show the user, for each setting, the copy counts per
   component, how many copies are beyond the gate's kinds, and five sample
   copies. The user picks; record it as D-29 in decisions.md, in design §3
   and §4, and in `LEVEL_ARGS`. Tests: none.
3. **`tools/dup.py`.**
   - The `nightly` and `deep` presets from D-29. Near-miss and semantic
     copies join groups with their kind and similarity and are reported
     with the state `reported`; the gate's kinds are still matched against
     the baseline, so these reports show the gate state too. Both levels
     list expired `temporary` entries and never fail on a copy.
   - jscpd's HTML report for the nightly and deep levels, under
     `build/dup/<level>/html/`.
   - The deep level downloads the model when it is missing
     (`--semantic-download`, printing its size first) and honours
     `JSCPD_CACHE_DIR` (D-28). It adds `--history` and puts the trend in
     its reports.
   - `issue LEVEL --current FILE`: renders the tracking-issue body from
     the current one, rewriting only this level's section (between
     `<!-- dup:LEVEL:start -->` and `<!-- dup:LEVEL:end -->` markers) and a
     hidden state block holding the gate's counts and the expired list. It
     writes `build/dup/<level>/issue-body.md`, and `issue-comment.md` only
     when those counts or that list changed (D-27). The workflow only posts
     these files.
   - `mcp`: finds jscpd through `workspace.py` and runs `jscpd --mcp` on
     the repo root with `tools/dup/jscpd.json` and `--kind exact,renamed`
     (adjusted to what step 1 found), passing stdio through untouched
     (D-25).
   - `jscpd -- ARGS`: runs the found jscpd with ARGS, adding `--config
     tools/dup/jscpd.json` unless ARGS hold `--config` or `-c`, and exits
     with jscpd's code (D-25).
   - The README's commands and report table.

   Tests (`tools/tests/dup/`, canned data):
   - parsing near-miss and semantic copies, and their state in the
     reports (golden files regenerated and reviewed);
   - the issue body: from an empty body, keeping the other level's
     section, a comment when the gate's counts or the expired list change,
     none when they don't;
   - the passthrough's argument list (config added, config given), and
     its exit code;
   - the `mcp` command line;
   - the model download decision (present, missing) without downloading.
4. **`.github/workflows/dup.yml`** (design §8, D-26 to D-28).
   - Triggers: nightly and weekly crons on `main`, `workflow_dispatch`
     with a level input (deep by default), and `pull_request` on
     `.github/workflows/dup.yml`, `tools/dup.py`, `tools/dup/**` and
     `tools/tests/dup/**`.
   - One job per level (`ubuntu-latest`, `setup-python`, `pip install -r
     tools/requirements-dev.txt`): the crons run their level, a dispatch
     the chosen one, a PR both.
   - The deep job checks out full history and caches `JSCPD_CACHE_DIR`
     with `actions/cache`, keyed by the jscpd version and model. Its
     timeout comes from step 1's measurement.
   - Each job writes `summary.md` to the job summary and uploads
     `build/dup/<level>/` (reports and HTML) as an artifact. No SARIF
     upload.
   - The issue step: on `main`, `gh` finds the issue by its label (create
     it when missing), passes its body to `tools/dup.py issue`, edits the
     body and posts the comment when there is one; elsewhere it prints
     both files to the log and the job summary. `issues: write` only on
     the jobs that need it, and a concurrency group so two runs never edit
     the issue at once.
   - The steps call `tools/dup.py`; the YAML holds no report logic.

   Tests: the PR's own `dup.yml` run (both levels pass, artifacts present,
   issue dry run printed), plus whatever workflow lint the repo already
   runs.
5. **MCP configs** (D-25).
   - `.mcp.json` with a `jscpd` server running `tools/dup.py mcp` from the
     repo root. Choose an interpreter command that starts on Windows, in
     WSL and in the cloud container (`python` is missing on some Linux
     images; `python3` can be a Store stub on Windows); if no single
     command works everywhere, say so in the PR and the docs.
   - The same server in each project-level MCP file step 1 found for
     Codex and Antigravity; for an agent with none, a line in
     `docs/development.md` (step 7).

   Tests: a test that reads each MCP config and checks it runs
   `tools/dup.py mcp`.
6. **Skills** (D-24).
   - Copy `skills/<name>/SKILL.md` for `jscpd`, `dry-refactoring`,
     `codebase-refactoring`, `compare-codebases` and `code-migration` from
     jscpd's `v5.4.4` tag into `.claude/skills/<name>/`.
   - In each: a header naming the source (repository, tag, path) and what
     was changed; every `npx jscpd` as `python tools/dup.py jscpd -- ...`
     with the options our config already sets dropped; ignore advice
     pointing at `tools/dup/jscpd.json`.
   - Check each against the repo rules: a skill that edits or deletes
     code says to follow design §11 and D-17 (behaviour kept, no shims,
     `baseline.yaml` through `update` in the same PR, no edits to
     generated outputs, asking before a wire or safety-rule change), and
     that agents start a reduction only when the task asks for one (D-12).
     Record every adaptation in the PR.
   - jscpd's licence (MIT) beside the copies, following how `vendor/`
     keeps third-party licences.
   - An `.agents/skills/<name>/SKILL.md` stub for each, in the existing
     stubs' form.

   Tests: extend the repo's existing skill and stub test if there is one;
   otherwise add one checking every `.claude/skills/` skill has a stub with
   the same name and description, and that no vendored skill says `npx
   jscpd`.
7. **Docs.**
   - `docs/agent-workflow.md`: agents act on duplication only when CI flags
     it in their task (a failing gate, a finding on their PR); the jscpd
     skills and when to use them.
   - `.claude/skills/review-pr/SKILL.md`: report new and newly accepted
     copies from the `baseline.yaml` diff, and check each new entry's
     category and fields.
   - `docs/development.md`: the nightly and deep levels and their
     schedule, the tracking issue, how to dispatch a deep run, the model
     download and cache, the MCP server, the passthrough, and how to add
     the server to an agent without a project file.

   Tests: `gen` (the docs links).
8. **Co-change counts** (D-30, added by the user while building X1b).
   The deep level counts, per copy group, the commits that changed two or
   more of its copies, following each copy with `git log -L`, and ranks the
   groups most often changed together in `summary.md` and the issue's deep
   section; `dup-report.txt` and `dup-report.json` carry each group's count.
   Without full history the reports say there are no counts. Docs: the
   README, `docs/development.md` and design §8 and §12.

   Tests: counts from a real git history (copies added together, one copy
   changed alone, overlapping copies, a copy git can't follow, no or
   shallow history) and the counts in each report.
9. **Priority score** (D-31, added by the user while building X1b). The
   deep level scores each copy group from co-changes, drift, copies
   repeated per board, copies that must stay in sync, the critical areas
   (`critical` in `tools/dup/components.yaml`), copy count and a test gap,
   with its reasons; the job summary and the issue's deep section list the
   highest first. Docs: design §11, the README and `docs/development.md`.

   Tests: each signal's points, overlapping copies, test-only halving, the
   test gap's include and import detection, the critical list (every
   prefix holds scanned files) and the score in each report.

Run `python tools/validate.py --only dup` while iterating, and
`python tools/validate.py affected` before pushing (Linux).

## Part 2 — the user's PC (Windows)

- **B1.** `python tools/dup.py nightly` and then `python tools/dup.py deep`
  once on Windows: the deep run downloads the model into
  `%LOCALAPPDATA%\jscpd\cache` (or `JSCPD_CACHE_DIR`), both write their
  reports and HTML, and the counts match the PR's Linux run. Record both
  run times.
- **B2.** In a local Claude Code session, approve the `jscpd` project MCP
  server and ask it to check a snippet copied from a known copy: it names
  the copy. Start the server once from WSL too.
- **B3.** Run one adapted skill's commands on Windows (the `jscpd` skill's
  summary through `python tools/dup.py jscpd -- --summary`), and read the
  five skills once as a user would.

The PR stays a draft until Part 2 is done. Record the results in the PR's
Validation section. The first dispatch on `main`, which creates the
tracking issue, happens when X2's planning dispatches its deep run
(roadmap, X2 onwards).

## Gate

- The PR's affected jobs: a `.github` change selects every job's amd64
  cell. No `ci:full`.
- The `dup.yml` run that the PR's own changes trigger: both levels pass,
  their artifacts and job summaries are there, and the issue dry run is
  printed.
- The Windows runs in Part 2 (B1). No bench.

## Exit criteria

- `dup.yml` runs both levels on the PR, with reports, HTML, job summaries
  and the issue dry run; the deep job reuses the model from the cache on a
  second run.
- `tools/dup.py nightly` and `deep` work on Linux and Windows with the
  settings of D-29, and the deep run fits the 45-minute limit of D-28 or
  the user has agreed a change.
- The MCP server starts from `.mcp.json` on Windows and in WSL and answers
  a snippet check.
- The five adapted skills and their stubs are in place, with no `npx
  jscpd`, and the agent workflow and `/review-pr` describe the duplication
  rules.
- design §12's X1b open facts are answered and D-29 is recorded.

## Size

About 2000 changed lines (`dup.py` about 300 and its tests about 350,
`dup.yml` about 150, the five skills about 950 adapted from upstream, MCP
configs and their test about 50, docs about 200). One phase. Ratings: D 5,
I 6.
