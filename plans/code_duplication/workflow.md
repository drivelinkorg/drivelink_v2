---
name: Code duplication
prefix: X
branch_prefix: code_duplication
base: main
roadmap: roadmap.md
state: active
---

# Code duplication — Workflow

Phases run with `/phase code_duplication [id]` under the rules in
[docs/agent-workflow.md](../../docs/agent-workflow.md). This file holds only
what this initiative adds. Each phase branches
`code_duplication-phase-<id>` from `origin/main` and opens its PR into
`main`.

## Read

- [design.md](design.md), all of it, in every phase.
- Once X1a has merged: the duplication section of
  [docs/development.md](../../docs/development.md) (the gate, the baseline
  and the acceptable categories) and `tools/dup/README.md`.
- For X1a and X1b: the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md).
- For a reduction phase: the `CLAUDE.md` and README of every area it
  touches, and the latest deep report (the tracking issue).

## Parts

Every phase has a Part 1 and, when it needs the user's PC, a Part 2 (D-15,
D-36). Its plan lists the steps of each.
- **Part 1** runs in a cloud Claude Code session: code, Linux checks, docs,
  CI workflow changes. From X2 on it needs nothing from the PC (D-36).
- **Part 2** runs on the user's PC: the one-time Windows run of a new or
  changed check, Windows setup and `tools/doctor.py`, trying the MCP server
  and skills in local agent sessions, and the bench.

A phase with a Part 2 keeps its PR a draft until Part 2 is done. The session on the PC resumes
from the first unticked step of the PR description. Bench steps in Part 2
follow [docs/bench.md](../../docs/bench.md); a check the bench can't run
yet is deferred to the [hardware checklist](../hardware-checklist.md).

## Extra rules

- A reduction keeps behaviour. Removing a copy must not change the wire, a
  safety rule, hot-path timing or board memory unless the user approves it
  first (D-17).
- No shims: every caller of the old copies moves to the shared code in the
  same PR, and the copies are deleted (D-17).
- Use `python tools/dup.py update` for stale and out-of-date entries and
  `accept` for new or grown copies. To classify a known group that stays,
  edit its category, reason and required category fields. The CLI manages
  group keys, locations and membership. Per-MCU hot-path entries need a
  measurement or explicit reasoning. Temporary entries need an issue and an
  expiry condition (D-6, D-18, D-38).
- Never edit generated outputs to remove a copy; change the generator or
  its definitions (D-7).
- Agents act on duplication found by CI in their own task; they don't
  start unrelated reductions (D-12).

## Facts to check

X1a and X1b settle the open facts listed in design §12 with a run on this
repo, and record each result there with its source.

## Gate

- X1a added a check, a CI job and setup changes: `ci:full` on its PR, and
  a one-time local Windows run in Part 2.
- X1b adds `dup.yml`: the PR's affected jobs (a `.github` change selects
  every job's amd64 cell), the `dup.yml` run its pull-request trigger
  starts, and the Windows runs in Part 2. No `ci:full`.
- Reduction phases: the affected checks only. The `dup` gate is selected
  for every change to scanned code, so CI confirms the smaller baseline.
- A reduction phase that touches firmware names the bench checks for the
  areas whose device behaviour it could change, in Part 2.

## Related initiatives

- [HIL automation](../hil_automation/workflow.md): X1a adds a check to
  `tools/validate.py`, and reduction phases may touch `host/test/hil/` and
  `tools/`. Expect conflicts there with HIL phases D and E. A phase that
  changes what they assume edits their roadmap sections.
- [Aux controller](../aux_controller/workflow.md) (paused): reduction
  phases may touch `aux_controller/` and
  `firmware/components/mod_aux_link/`. Edit the aux implementation plan if
  a shared helper changes what a later aux phase assumes.
