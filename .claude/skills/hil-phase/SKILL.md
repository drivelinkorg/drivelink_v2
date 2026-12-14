---
name: hil-phase
description: Run the next HIL automation phase (plans/hil_automation/) from where the last session stopped, in the drivelink_v2 repo. Use when the user says to continue, resume or start the next HIL phase or sub-phase, names one (C1, C2, D, E ...), or invokes /hil-phase with no other prompt. Optional argument is the phase or sub-phase id; without one, take the next phase in plans/hil_automation/status.md.
---

# Run a HIL automation phase

This file lives in the repo at `.claude/skills/hil-phase/SKILL.md` (Claude Code). `.agents/skills/hil-phase/SKILL.md` is a stub that sends Codex and Antigravity here. Edit only this file, and the stub's frontmatter if the name or description changes.

The work is planned in `plans/hil_automation/`:
- `design.md`: what gets built.
- `roadmap.md`: the phases, their scope, gate, and workflow.
- `status.md`: progress, handoffs, and notes for later phases.

One session runs one phase or sub-phase. Every phase is planned with the user before any code, ends in a PR into `main`, and then stops. (Phases A1–B1 reached `main` via `hil_automation` on 2026-12-10; that branch is retired.) Follow these stages in order and don't skip the approval points.

## Hard rules

- PRs go into `main`. Never merge a PR, and never push to `main` directly: plan and status changes travel in the phase PR.
- Decisions are the user's. Ask with options and a recommendation (recommended option first, at most 4 questions per round, each standing on its own). Record every answer in `plans/hil_automation/phase-<id>.md`.
- Ask before changing a safety rule, the DriveLink wire, or the fixture protocol (`fixture/docs/protocol.md`), and before wiring any harness or driving/toggling pins on a board (root `CLAUDE.md`).
- Read each `CLAUDE.md` along the path of every file before editing it. Where repo rules and this skill differ, follow the repo rules.
- Nothing in the repo may be named `aux` (with or without an extension): Windows reserves it.
- Git in worktrees: never use a bare `git stash`; set work aside with a WIP commit.
- After the PR is open, stop. The next phase starts only when the user says so.

## 1. Orient

1. Git:
   - Run `git fetch origin`.
   - If the session sits on a branch with unrelated uncommitted work, stop and tell the user.
2. Read `plans/hil_automation/status.md` in full on `origin/main` (`git show origin/main:plans/hil_automation/status.md`), then read the workflow in `roadmap.md`.
3. Pick the work:
   - the argument, if one was given (`C2`, `D`, `E`);
   - otherwise the first phase or sub-phase that is not `merged` and whose dependencies (roadmap "Depends on") are merged.
   - If a dependency is `in review`, check its PR with `gh pr view <n> --json state,mergedAt`. If merged, mark it `merged` in this phase's status update; if still open and needed, stop and wait (never stack on an open branch).
   - If the picked phase is `in progress` and its branch exists on origin, resume it: read its `phase-<id>.md` (`Next:` line and checklist) against the branch's commits, tell the user where it stands, and continue from `Next:`.
4. Branch (no sync step: phases branch directly from `origin/main`):
   - If `hil_automation-phase-<id>` exists on origin, switch to it and pull.
   - Otherwise create `hil_automation-phase-<id>` from `origin/main` and say so.
5. Read for the phase:
   - its section in `roadmap.md`, the Continuity section, and every note in `status.md` addressed to it or to later phases;
   - the handoff notes in `status.md` of the phases it builds on, with the READMEs they link;
   - the sections of `design.md` it implements;
   - every `CLAUDE.md` on the paths it touches;
   - `plans/hardware-checklist.md` and `docs/bench.md` for bench state, ports, and safety rules.

## 2. Plan with the user (approval point)

1. Ask the open questions for this phase in rounds, each with 2 to 4 options and a recommendation first.
2. **Size it.** Estimate changed lines (code, tests, and docs; generated outputs not counted). If over ~4,000 lines, propose splitting into sub-phases (`<N>a`, `<N>b`, …) with their own branches, PRs, and status rows.
3. Post a concise plan summary (files, steps, tests, gate, bench runs, exit criteria, size estimate) and start building only after user agreement.
4. Record the agreed plan in `plans/hil_automation/phase-<id>.md` with a `Next:` line at the top and a step checklist (`- [ ]`) with tests per step, link it from `roadmap.md`, set the phase `in progress` in `status.md`, and commit on the phase branch.

## 3. Build

- Implement step by step in plan order, committing after each completed step, ticking `- [x]`, and updating `Next:` in `phase-<id>.md`.
- Pure logic gets native/unit tests in the same step as the code. New components get a README; affected READMEs and `docs/` update in the same PR.
- Third-party sources stay untouched in `vendor/` with `vendor/MANIFEST` and notices manifests updated.
- Never hand-edit generated files; run the generators and check with `python tools/validate.py --only gen`.
- If this phase changes something a later phase's scope assumes, update `roadmap.md` and `design.md` in this PR.

## 4. Check

1. CI is the gate; iterate locally with `python tools/validate.py --only ...` and `quick` at zero warnings (no local `full`). Run any new or changed check once locally on Windows, and apply the `ci:full` PR label when adding a check or changing `tools/setup_linux.sh` / CI images.
2. Read `build/validate/summary.json` before claiming any check passed.
3. Bench runs: follow `docs/bench.md`, get harness wiring approval before wiring, ask before driving outputs or toggling `EN`/`GPIO0` (unless covered by qualified standing approval), keep reset lines open-drain only, restore configuration afterwards, record deferred checks in `plans/hardware-checklist.md`, log actual runs in `plans/hardware-log.md`, and keep `#board-state` current.

## 5. Record and finish

1. Update `plans/hil_automation/status.md`: state `in review`, handoff note (what later phases can use with README links, known limits, deviations from design), and notes for later phases.
2. Update `phase-<id>.md` so every step is ticked and `Next:` names PR review/merge.
3. Push the branch and open a PR into `main` (`gh pr create --base main`) naming what ran locally (with commit SHA) and what is left to CI, plus bench results. Record the PR link in `status.md` and push.
4. Report the summary and PR link to the user, then stop until the next phase is requested.
