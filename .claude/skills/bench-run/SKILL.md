---
name: bench-run
description: Run a DriveLink PR's bench steps on the bench PC (a phase's Part 2, B0, B1 ...), push the fixes they need, and record the results in the PR, the hardware log and the board state. Use when the user says to run the bench part, Part 2 or the hardware checks of a PR, or invokes /bench-run. Argument is the PR number; without one, use the PR of the current branch.
---

# Run a PR's bench steps

This file lives at `.claude/skills/bench-run/SKILL.md`; `.agents/skills/bench-run/SKILL.md`
is a stub that sends Codex and Antigravity here. The shared rules are in
[docs/agent-workflow.md](../../../docs/agent-workflow.md) (Hard rules,
Bench); the bench rules themselves are the root `CLAUDE.md`'s Hardware checks
and [docs/bench.md](../../../docs/bench.md). They win over this file.

Don't read the guide's human content (`guide/src/content/`, its
diagrams, `guide/screenshots.json`): the code and the
[agent docs](../../../docs/README.md) are the sources
(docs/agent-workflow.md, Hard rules).

## 1. Orient

1. `git fetch origin`. Check out the PR's branch (`gh pr checkout <n>`) and
   pull. If the session sits on unrelated uncommitted work, stop.
2. Read the PR description (the Part 2 steps and what Part 1 left), the plan
   (`phase-<id>.md`, its bench section and exit criteria), the initiative's
   `workflow.md` (Bench, Extra rules), `docs/bench.md`, and the board state
   and deferred checks for this phase in `plans/hardware-checklist.md`.
3. Run `python tools/doctor.py --for bench` and confirm
   the inventory, the ports and the lock with `python tools/hil.py status`.
   If a board or port is missing, stop the hardware work, report the
   blocker and which steps are pending, and continue with what doesn't need
   it.
4. Tell the user the bench state the steps need (boards, jumpers, supplies
   off or on, what is held in reset) and wait for them to confirm it.

## 2. Run

- Run the steps in order. Hold the shared lock. Ask before each step that
  flashes a board, drives output pins, wires a harness or toggles reset
  lines, unless a qualified standing approval covers exactly that step.
- Keep each run's evidence under the bench state folder and note its path.
- A step that fails: find the cause before rerunning. A fix goes in a
  commit on the branch (`<id>: <what the bench found>`), with its tests, and
  the local checks for it (docs/agent-workflow.md, Checks). Rerun the
  steps the fix can affect.
- After the last step, restore the configuration: the images, layouts and
  settings the board state names, disarmed, jumpers removed, local bench
  config reverted.

## 3. Record

1. One short row per actual run at the top of `plans/hardware-log.md`
   (`python tools/hil.py log RUN --write` for HIL runs). Update the board
   state and the checklist verdicts in `plans/hardware-checklist.md`. These
   go in the same push as the last fix, or alone if there is none.
2. The PR description: tick the bench steps, add a results table (step,
   verdict, measurements, evidence path), the bench fixes with their local
   checks, and the deferred checks.
3. Push. Don't wait for CI.
4. If a fix changed device behaviour, ask the user which review to run on
   it (docs/agent-workflow.md, Review). Name what was not rerun on the
   bench after a review fix.
5. If every required step passed, `gh pr ready <n>`. Tell the user the
   results, what is deferred and the PR link. Then stop.
