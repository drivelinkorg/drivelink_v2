# Engineering Handbook — Phase E1 plan

Agent-doc checks, index and access rule. Roadmap:
[E1](roadmap.md#e1--agent-doc-checks-index-and-access-rule-implementation).
Design §2 and §10; decisions D-16, D-19 and D-22 to D-28 (taken in this
plan, 2026-12-20).

## Findings the plan rests on (main at dc859c5)

- 219 tracked Markdown files outside `guide/` and `vendor/` hold 1,559
  relative links. A prototype scan finds 4 broken: a dead anchor in
  `plans/aux_controller/handoffs.md` (frozen) and in
  `plans/aux_controller/implementation.md`, and links to the not yet
  written `plans/hil_automation/phase-d.md` from `handoffs.md` and
  `phase-c2b.md` (both write-once records).
- 35 absolute links to this repository: 34 pinned to commits (`f0c5c8e3`,
  `5027f7a`), 1 to `blob/main`.
- 13 `CLAUDE.md` files have an `AGENTS.md` symlink (git mode 120000);
  `aux_controller/CLAUDE.md` and `fixture/CLAUDE.md` have none.
- 21 candidate component directories have no README; about half are real
  components (`firmware/platforms/stm32/boot`, `cortex_m7`, the ESP-IDF
  `core`, `core_os`, `diag` and `rtos_util` backends,
  `firmware/targets/esp32s3`, `tools/gen`, `tools/hwcaps`,
  `tools/validation`, `host/test`), the rest build or data folders.
- Search exclusion, tested in a scratch repository: Claude Code's Grep
  skips a directory listed in `.ignore` or `.rgignore` at the root and finds
  it when given that directory as its path; Glob honours neither. Codex
  and VS Code are verified in the local session (step 5).
- `config.DOCS` drops `docs/` and `**/*.md` from every check's inputs unless
  `reads_docs`; `ci_affected.CI_JOBS` maps CI jobs to checks; small Python
  jobs (`hil-unit`) are a checkout plus setup-python.

## Decisions taken in this plan

- D-22: the `docs` check runs in a new light CI job `docs` (checkout,
  setup-python, no container), selected through `--affected`.
- D-23: the link check skips frozen records: `plans/*/handoffs.md`,
  `plans/*/phase-*.md` and, from E2, `docs/decisions/*.md`.
- D-24: the search exclusion is a root `.rgignore` (not `.ignore`) listing
  `guide/src/content/`, so editors' default search keeps the guide.
- D-25: component READMEs: the check's data names component roots by
  pattern, an exempt list (build and data folders), and a pending list of
  today's gaps, each entry naming the E6 phase that writes the README and
  removes it.
- D-26: `docs/README.md` is hand-written, one line per agent doc, grouped by
  the hierarchy (design §2); generated families and each
  `plans/<initiative>/` are folder entries. The check fails on a doc
  neither listed nor under a listed folder.
- D-27: absolute links to `blob/main` and `tree/main` of this repository
  must resolve in the working tree; commit-pinned links are skipped.
- D-28: the access rule (D-16) covers the human content
  (`guide/src/content/`, `guide/src/components/diagrams/`,
  `guide/screenshots.json`); guide code, tests and generated data stay
  readable for build fixes.

## Steps

1. **The check tool.** `tools/agent_docs.py check` with its data
   `tools/agent_docs.yaml` (component patterns, exempt, pending with E6
   phase, frozen globs, index path). It reads the file list and modes from
   `git ls-files -s` (so case and symlinks behave the same on Windows) and
   reports, per file and line:
   - relative links and images resolve to a tracked file or directory;
     `#anchors` in Markdown targets match a heading (GitHub's slug rules,
     duplicate suffixes) or an HTML `id`/`name`; `#L<n>` on other files is
     accepted; links inside code spans and fences are ignored;
   - `blob/main` and `tree/main` links to this repository resolve (D-27);
   - every `CLAUDE.md` has an `AGENTS.md` entry with mode 120000 pointing at
     `CLAUDE.md`;
   - every directory matching a component pattern has a README, unless
     exempt or pending; a pending entry whose README now exists fails as
     stale (D-25);
   - every agent doc is listed in `docs/README.md` or under a listed folder
     (D-26).
   Tests: `tools/tests/test_agent_docs.py` (fixture trees for each rule:
   anchors with code, punctuation and duplicates, HTML anchors, fences,
   frozen skips, main links, symlink modes, component pending and stale,
   index coverage).
2. **Wiring.** `config.Check('docs', ..., reads_docs=True)` in
   `tools/validation/checks.py` with inputs: tracked Markdown, the tool,
   its data and tests, and the component roots (so a new component
   directory selects it). `CI_JOBS['docs']` in
   `tools/validation/ci_affected.py`; the `docs` job in
   `.github/workflows/ci.yml`; tests for the selection in
   `tools/tests/validate_tests/`. `docs/development.md`: the check in the
   validation list, a row in Checks before a PR, the job in CI.
3. **Fixes found by the check.** The anchor in
   `plans/aux_controller/implementation.md`; the `AGENTS.md` symlinks for
   `aux_controller/` and `fixture/`; any other finding the final tool
   reports outside frozen records.
4. **The index.** `docs/README.md`: the information hierarchy (design §2)
   and one line per agent doc.
5. **The access rule and search exclusion (D-16, D-24, D-28).** The rule in
   the root `CLAUDE.md`, `docs/agent-workflow.md` (Hard rules) and the
   `/phase`, `/change`, `/review-pr`, `/bench-run` and `/promote` skills;
   the root `.rgignore`; `guide/CLAUDE.md` says how `/guide` searches its
   pages (an explicit path, or `rg --no-ignore-dot`). Design §2 and §10
   are updated to `.rgignore` and D-28. The PR records what the exclusion
   hides from Claude Code's Grep and Glob, and, from the local session,
   Codex and VS Code.
6. **Roadmap notes.** Each E6 section notes the pending READMEs it must
   write.

## Gate

- `python tools/validate.py --only docs` while iterating, `affected`
  before pushing.
- Changes under `tools/validation/` and `.github/` select every CI job in
  `amd64`; no `ci:full`.
- The new check runs once locally on Windows in a local session (D-12),
  with the Codex and VS Code checks of step 5; the PR stays a draft until
  then.
- No bench.

## Exit criteria

- The `docs` check passes locally and in CI, with its unit tests.
- `docs/README.md` covers every agent doc; both new `AGENTS.md` symlinks
  exist; the pending README list names an E6 phase per entry.
- The access rule is in the root `CLAUDE.md`, the agent workflow and the
  five skills; `.rgignore` is in place and its effect per tool is recorded.
- The Windows run is recorded in the PR.

## Size

About 1100–1500 lines: the tool about 400, tests about 350, the index about
250, data, wiring, CI and docs about 200, rules and skills about 50.
