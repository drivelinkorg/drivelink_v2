# Phase AF3 — Triage and the harvest

Adds the `/triage` skill and fills the feedback with what past PRs already found.
Design: [design.md](design.md) §4, §5, §7 and §9. Decisions: D-4, D-12, D-16, D-17,
D-28, D-33 and D-34 in [decisions.md](decisions.md). Agreed with the user on
2026-12-24.

## Steps

| # | Step |
|---|---|
| 1 | This plan, D-33 and D-34, the design edits and the status rows |
| 2 | `tools/feedback.py`: `show GHSA-...` prints a draft advisory as quoted data, `list --security` lists the drafts, and a plain `list` never mentions them (tests: `test_feedback.py`: drafts, no access, `--json`, a wrong ID, a published one) |
| 3 | The `/triage` skill, its stub and its row in the skills table |
| 4 | `docs/bench.md`: a board that times out on `info` may run firmware with an older protocol version (from a memory note) |
| 5 | The harvest: three read-only subagents read the sources; this session merges repeats and checks each finding against `main` |
| 6 | One round with the user: each finding with its evidence and a proposed verdict. What they approve is filed, and the verdict recorded with `feedback.py triage` |

## The harvest

- **Sources:** the 200 PRs up to #396 (design §1), the newer PRs up to the day of
  the harvest, `plans/aux_controller/handoffs.md`, `plans/hil_automation/handoffs.md`
  and the memory notes on the PC.
- **Bar:** critical and normal findings, and a minor one only when several PRs
  name it. The user also gets the titles of what was left out for this reason.
- **Dropped:** what is fixed on `main`, and what an open issue or a planned phase
  covers.
- **Repeats** become one issue whose evidence lists every PR.
- **A security finding** goes only into a draft advisory, and the user is told at
  once.
- **No fix rides along:** a bug becomes a report.

## Gate

The affected CI jobs. No `ci:full`, no bench run.

## Exit criteria

- Every harvested report has a verdict: `list --state new` shows none of them.
- The skill covers the six points of design §7.
