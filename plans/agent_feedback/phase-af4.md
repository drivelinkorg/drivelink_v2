# Phase AF4 — Summary issue

Adds the issue that shows the state of all feedback, kept up to date by a daily
workflow. Design: [design.md](design.md) §8. Decisions: D-11, D-20, D-31 and D-33
to D-35 in [decisions.md](decisions.md). Agreed with the user on 2026-12-24.

## What was checked first

- **The bot:** the permission endpoint answers `none` for `github-actions[bot]`, so
  the text of an issue it owns is hidden from `search` and `add`. The summary is
  skipped by its label too, in case the user creates it.
- **PRs and reports:** the timeline of #403 names #400 as a PR that mentions it, with
  the PR's description. #400 only filed it, so a mention doesn't show that a PR fixes
  a report.
- **Comments:** the repository has 42 issue and PR comments, so reading them all in
  one list costs less than one request for each report.

## Steps

| # | Step | Tests (`test_feedback.py`) |
|---|---|---|
| 1 | This plan, D-33 to D-35, the design edits and the status rows | |
| 2 | `report`: the sections of design §8, printed. At most 10 rows each | Each section, hostile titles, comments by strangers, no request for advisories, nothing written |
| 3 | `report --post`: the label, the issue and the comment of D-33 | A new issue, an edited one, the comment once and again after the number dropped |
| 4 | `.github/workflows/feedback.yml`: daily and by hand on `main`, a dry run on PRs that change it or the command | |
| 5 | `tools/feedback/README.md` and `docs/development.md`; the label `feedback` off the test issues #402 and #403 | |

`show GHSA-...`, which a note from AF2 asked of this phase, is built in
[AF3](roadmap.md#af3--triage-and-the-harvest), where `/triage` needs it (agreed with
the user on 2026-12-24).

## Gate

The affected CI jobs, and the dry run of `feedback.yml` on the PR, which shows the
issue text. No `ci:full`, no bench run.

## Exit criteria

- The dry run on the PR shows every section, from the repository's own issues.
- After the merge, the first run on `main` creates the issue, and the user
  subscribes to it.
