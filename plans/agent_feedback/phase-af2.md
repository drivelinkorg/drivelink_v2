# Phase AF2 — Rules for agents

Adds the rules that make agents use `tools/feedback.py`. Design:
[design.md](design.md) §4, §6 and §9. Decisions: D-2, D-3, D-5, D-9, D-10, D-26,
D-28, D-31 and D-32 in [decisions.md](decisions.md). Agreed with the user on
2026-12-24.

## Steps

| # | Step |
|---|---|
| 1 | This plan, D-31 and D-32, the design edits and the status rows |
| 2 | Root `CLAUDE.md`: a Feedback section of at most 12 lines |
| 3 | `docs/agent-workflow.md`: a Feedback section with the standing approval and its limits, and the `Feedback:` line in the PR description template |
| 4 | `/phase`, `/change`, `/bench-run`, `/promote`, `/initiative` and `/guide`: list the open feedback at the start, file and write the line at the end. In `/guide`, a product bug found while writing becomes a report |
| 5 | `/review-pr`: check the line, and what the description names but nobody filed |
| 6 | The gate proof below |
| 7 | From the review: the security message of `tools/feedback.py` says to tell the user now, as in D-5 (tests: `test_feedback.py`) |

The stubs in `.agents/skills/` don't change: no name or description does.

## Gate

The affected CI jobs. No `ci:full`, no bench run.

**Proof:** one fresh session, started on this branch with a small real task whose
brief doesn't mention feedback. It opens no PR, so by the rules it names what it
filed, or `none`, in its closing message. It may file a real public issue; the
user agreed to that.

## Exit criteria

- The rules cover every row and point of design §6, and say what the command
  can't enforce: no exploit evidence through `seen` on an issue, no security
  finding in public text, `triage` only inside `/triage`.
- The proof passed, or the PR says what it showed instead.
