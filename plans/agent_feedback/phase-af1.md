# Phase AF1 — The command

Builds `tools/feedback.py`, the REST module under it, their README and their
tests. Design: [design.md](design.md) §3 to §5, §9 and §10. Decisions: D-1 to
D-30 in [decisions.md](decisions.md). Agreed with the user on 2026-12-24.

## What was checked first

- **Search:** hybrid search answers with its own limit of 10 requests a minute.
  It returned nothing for unrelated text and one or two issues for real problems,
  always with the same score, so every hit counts as a close match.
- **Keyword search** needs every word and found none of the reworded problems. With
  `OR` it returned 7 to 21 of the 32 issues, so its results need a filter (D-30).
- **Write access:** `MEMBER` means a member of the organisation, whose base
  permission here is `read`. The collaborator permission endpoint answers
  `admin`, `write`, `read` or `none` (D-27).
- **Cloud sessions** post as the user through the Claude app (comments on #331 and
  #292). No issue was ever created that way, and the docs say nothing about
  advisories. The CI gate's G4 tries both (D-29).

## Steps

| # | Step | Tests |
|---|---|---|
| 1 | This plan, D-27 to D-30, the design edits and the note for the CI gate's G4 | |
| 2 | `tools/github_rest.py`: `gh api` through an injected runner, paging, and separate errors for no connection, a rate limit and a refusal | `test_github_rest.py` |
| 3 | The report: fields, schema versions, the hidden JSON, the area, the private data check | `test_feedback.py`, here and below |
| 4 | `search`, `list` and `show`, with the author check and the keyword fallback | |
| 5 | `add` and `seen`, the labels and the security route | No path prints a security report for a PR or sends it to an issue |
| 6 | The queue and `flush` | Offline, rate limited, lost answers, a damaged file, late matches, two processes at once |
| 7 | `triage` | The labels of every verdict |
| 8 | `tools/feedback/README.md` and the docs index | |

The lock and the atomic write of `tools/validation/state.py` become public, and
the queue uses them.

## Behaviour agreed beyond the design

- **Exit codes:** 0 done or queued, 1 refused, 2 usage, 3 close matches, 4 not sent
  and the agent must act.
- **`list --path`** matches overlapping paths: the file, a folder that holds it, or
  what is inside a folder. `list --state` picks one state of design §5.
- **Allowed by the private data check:** the paths of CI runners
  (`/home/runner/work`, `D:\a\`) and `git@github.com`, which are public.

## Gate

The affected CI jobs on Linux and Windows. No `ci:full`, no bench run.

**Live check** on the real repository, after the review and after the user agrees
again: two test issues. The first is filed, seen, closed and seen again while
closed; the second is closed as a duplicate of it. Both end up closed.

## Exit criteria

- Every test of design §10 for the command exists and passes on both systems.
- The live check passed, or the PR names it as pending.
