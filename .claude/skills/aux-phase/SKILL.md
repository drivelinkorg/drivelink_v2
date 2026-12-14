---
name: aux-phase
description: Run the next implementation phase of the DriveLink auxiliary controller (plans/aux_controller/) from where the last session stopped, in the drivelink_v2 repo. Use when the user says to continue, resume or start the next aux controller phase or sub-phase, names one (phase 3, 3b ...), or invokes /aux-phase with no other prompt. Optional argument is the phase or sub-phase id; without one, take the next phase in plans/aux_controller/status.md.
---

# Run an aux controller phase

This file lives in the repo at `.claude/skills/aux-phase/SKILL.md` (Claude Code). `.agents/skills/aux-phase/SKILL.md` is a stub that sends Codex and Antigravity here. Edit only this file, and the stub's frontmatter if the name or description changes.

The plans are in `plans/aux_controller/`: `design.md` (what gets built), `implementation.md` (each phase's scope and gate), `status.md` (the phase table) and `handoffs.md` (handoffs and notes for later phases written before 2026-12-14; the notes for Phases 9–12 still apply). `implementation.md`'s Workflow and Continuity sections predate this skill: where they differ (plans recorded in its sections, `Next:` lines, handoffs in status), follow this skill. **The phase's PR is its record:** step progress, validation results and the handoff go in the PR description, not in repo files. One session runs one phase or sub-phase, planned with the user before any code, and stops when its PR is ready for review.

## Hard rules

- PRs go into `main`. Never merge a PR and never push to `main`.
- Decisions are the user's. Ask with options, the recommended one first, at most 4 questions per round, each standing on its own (AskUserQuestion in Claude Code, otherwise in chat). A decision that changes the design goes into `design.md` in this PR.
- Ask before changing the wire protocol or a safety rule, and before driving output pins on a board (root `CLAUDE.md`). If the design turns out wrong or incomplete, stop and ask.
- Read each `CLAUDE.md` along the path of every file before editing it. Where the repo rules and this skill differ, follow the repo rules.
- Nothing in the repo may be named `aux` (with or without an extension). Never use a bare `git stash` in worktrees; set work aside with a WIP commit.
- Don't commit progress notes, ticks or `Next:` lines to the repo: they live in the PR description. A push that changes only `plans/` reruns CI for nothing.
- Stop once the PR is ready for review. The next phase starts only when the user says so.

## 1. Orient

1. Run `git fetch origin`. If the session sits on a branch with unrelated uncommitted work, stop and tell the user.
2. Read `status.md` on `origin/main` (`git show origin/main:plans/aux_controller/status.md`) and pick the work: the argument if one was given, otherwise the first row that is not `merged`. A `paused` row starts only when the user says what it waited for (the F411, the RP2350) is on hand.
3. For an earlier phase that is `in review`, check its PR (`gh pr view <n> --json state,mergedAt`). Merged: set its row to `merged` in this phase's first commit. Still open: if this phase needs its code, stop and tell the user it waits for that merge (never stack on an open branch); if not, start from `main` as it is.
4. If the picked phase is `in progress`, find its draft PR (`gh pr list --head aux_controller-phase-<id> --state open`), read its description and the branch's commits, tell the user where it stands, and continue from the first unticked step.
5. Branch: switch to `aux_controller-phase-<id>` if it exists on origin and pull; otherwise create it from `origin/main` and say so.
6. Read only what the phase needs:
   - its section in `implementation.md`, and the Validation and CI section;
   - the notes in `handoffs.md` addressed to it or to later phases, and any "Notes from earlier phases" in its `implementation.md` section;
   - the sections of `design.md` it implements;
   - the PR descriptions of the phases it builds on; for phases merged before 2026-12-14, their handoff in `handoffs.md`;
   - the code, docs, READMEs and `CLAUDE.md` files of the areas in scope, enough to plan concretely (paths, tests, generator, the checks in `docs/development.md`);
   - for a bench phase, `docs/bench.md`, the board state in `plans/hardware-checklist.md` and the deferred checks there that name this phase. Read `plans/hardware-log.md` only when the phase needs bench history, and only the rows it needs (search by step or board);
   - for the F411, check the facts the phase relies on against primary sources (datasheet, reference manual, AN2606) and say in the plan what was checked.

## 2. Plan with the user (approval point)

1. Ask the open questions in rounds, each with 2 to 4 options and a recommendation first: structure and files, interfaces and wire encodings, the test approach, the gate and bench steps, and anything the earlier notes flag. Show what the code tells you in the question.
2. **Size it.** Estimate the changed lines (code, tests and docs; generated outputs not counted). Over about 4000, propose sub-phases (`9a`, `9b`, …), each with a scope, gate and exit criteria and its own branch, PR and status row.
3. Post a short plan summary (files, steps, tests, gate, bench runs, exit criteria, size) and build only after the user agrees.
4. Record the agreed plan once in `plans/aux_controller/phase-<id>.md`: the steps with their tests, the gate, bench runs and exit criteria, with no checkboxes and no `Next:` line. Link it from the phase's section in `implementation.md` (leave the scope text as it is), set the status row to `in progress` (add sub-phase rows if split), commit, push, and open a **draft PR** into `main` with the description below. Put the PR link in the status row in your next code commit.

## 3. Build

- Implement in plan order, committing in coherent steps. Pure logic gets native tests in the same step; the transport conformance suite grows with the code it covers. New components get a README; affected READMEs, Kconfig docs and `docs/` change in the same PR. New pure sources join the native test build.
- Definitions: edit `protocol/defs/` (or the `hwcaps` YAML) and run the generator; never hand-edit generated files. Third-party sources go into `vendor/` untouched, with a `vendor/MANIFEST` entry and a notices entry.
- When a step is done, tick it in the PR description (`gh pr edit <n> --body-file <file>`; editing the description runs no CI).
- Push at the end of a step or when stopping, not after every commit: each push to the draft runs CI. If the session stops mid-step, commit the work as WIP, push, and say in the description what is half done.
- If this phase changes what a later phase's scope assumes, edit that scope in `implementation.md` (and `design.md` if the design changed) in this PR; the same for the multi-controller and HIL plans. Deferred work moves into a named later phase. A finding a later phase must know goes at the end of that phase's `implementation.md` section under "Notes from earlier phases", in this PR.

## 4. Check

1. CI is the gate; local checks are for iterating (`implementation.md` Validation and CI, and the phase's gate):
   - Run the [checks before a PR](../../../docs/development.md#checks-before-a-pr) rows for the areas touched (the aux rows included) with `python tools/validate.py --only ...`, at zero warnings, and `quick` before pushing. No local `full`.
   - A PR that adds or changes a check or a toolchain runs that check once locally on Windows. Such a PR also gets the `ci:full` label.
   - Read `build/validate/summary.json`; never claim a check passed without its result. Every CI job that runs must pass.
2. Bench work follows `docs/bench.md`. Ask before driving outputs and restore the configuration afterwards. Phases 9 and 11 need their bench checks before the PR and Phase 12 its fixture gate; Phase 10 may defer. Report a blocked required check. A deferred check goes into `plans/hardware-checklist.md` with its pass criteria and a named later phase or equipment-dependent follow-up. Leave the board state current.
3. Each actual run gets one short row at the top of `plans/hardware-log.md`: date, step, what ran (board, commit or image), the verdict and the evidence path. `python tools/hil.py log RUN --write` writes it for HIL runs. The numbers go in the PR description, not the log.

## 5. Finish

1. Complete the PR description: every step ticked, deviations from the plan, validation and bench results or deferred checks, and the handoff.
2. In the last commit, set the status row to `in review` (and an earlier row to `merged` if found merged). Push, then mark the PR ready (`gh pr ready <n>`).
3. Tell the user what was built, the PR link, what to review and what is open. Then stop.

## PR description

```
<summary>. Plan: plans/aux_controller/phase-<id>.md.

## Steps
- [ ] 1. <step> (tests: <tests>)

## Validation
Local (at <sha>): <checks, from build/validate/summary.txt>. Left to CI: <jobs>. ci:full: <yes/no>.
Bench: <runs, results, evidence paths>. Deferred: <checklist entries>.

## Handoff
- Later phases can use: <what, with README links>
- Known limits: <...>
- Deviations from the design or plan: <...>
- Roadmap scopes or notes this PR edited: <...>

<the attribution line the session asks for>
```
