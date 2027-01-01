---
name: bench-run
description: Run a DriveLink PR's bench steps on the bench PC (a phase's Part 2, B0, B1 ...), push the fixes they need, and record the results in the PR, the hardware log and the open hardware checks. Use when the user says to run the bench part, Part 2 or the hardware checks of a PR, or invokes /bench-run. Argument is the PR number; without one, use the PR of the current branch.
---

# Run a PR's bench steps

The shared rules are in [docs/agent-workflow.md](../../../docs/agent-workflow.md)
(Hard rules, Feedback, Bench); the bench rules themselves are the root `CLAUDE.md`'s Hardware checks
and [docs/bench.md](../../../docs/bench.md). They win over this file.

Don't read the guide's human content (`guide/src/content/`,
`guide/src/components/diagrams/`, `guide/screenshots.json`; docs/agent-workflow.md,
Hard rules). The code and the
[agent docs](../../../docs/README.md) are the sources.

## 1. Orient

1. `git fetch origin`. Switch to the PR's branch (`python tools/pr.py view <n>`
   names it) and pull. If the session sits on unrelated uncommitted work, stop.
2. Read the PR description (the Part 2 steps and what Part 1 left), the plan
   (`phase-<id>.md`, its bench section and exit criteria), the initiative's
   `workflow.md` (Bench, Extra rules), `docs/bench.md`, and the deferred
   checks for this phase (`python tools/hwchecks.py list --phase
   <initiative>:<id>`). List the open feedback for the paths under test:
   `python tools/feedback.py list --path <path>`.
3. Run `python tools/doctor.py --for bench` and confirm
   the inventory, the ports and the lock with `python tools/hil.py status`. Record
   the state to restore: `python tools/hil.py status --all`, and before the first
   change `drivelink-cli instances` and the values (`get`) of the settings that the
   steps change. The S3 aux doesn't report its image; its `note` names it.
   If a board or port is missing, stop the hardware work, report the
   blocker and which steps are pending, and continue with what doesn't need
   it.
4. Tell the user the bench state the steps need (boards, jumpers, supplies
   off or on, what is held in reset). Wait for them to confirm it if a step uses a
   wired harness or power, or if the inventory and its notes don't settle what is
   wired. Steps on unwired boards start without a question
   ([approvals](../../../docs/bench.md#approvals)).

## 2. Run

- Run the steps in order. Hold the board's lock. Ask before a run on a wired harness that isn't
  confirmed, each rewiring and each reset line toggled outside an approved run.
  Flashing and unwired runs need no question. Never write option bytes
  ([approvals](../../../docs/bench.md#approvals)).
- `python tools/hil.py list` shows the groups and cases of a runner step, and which are wired.
  `python tools/hil.py confirm` shows which harness is confirmed and until when
  ([wiring confirmation](../../../docs/bench.md#wiring-confirmation)). If it isn't, show the user its lines
  (`confirm NAME --json`) in chat and ask; store a yes with `confirm NAME --by-agent`. Never pass
  `--client vscode`. A bench script with a wiring flag of its own needs a yes for each run.
- You can't start attended cases: give the user the
  command with `--attended` for a terminal of their own.
- Keep each run's evidence under the bench state folder and note its path.
- A step that fails: find the cause before rerunning. A fix goes in a
  commit on the branch (`<id>: <what the bench found>`), with its tests, and
  the closest test for it (docs/agent-workflow.md, Checks). Rerun the
  steps the fix can affect.
- After the last step, restore the configuration: the images, layouts and
  settings recorded in step 1.3, disarmed, jumpers removed, local bench
  config reverted.

## 3. Record

1. One short row per actual run at the top of `plans/hardware-log.md`
   (`python tools/hil.py log RUN --write` for HIL runs, `python tools/full_bench.py record RUN RUN` for a
   [full bench run on `main`](../../../docs/bench.md#full-bench-run-on-main) that passed). Add a file
   in `plans/hardware-checks/` for each new deferred check
   ([rules](../../../plans/hardware-checks/README.md)).
2. Close the open checks that the runs proved, whatever their phase. Run
   `python tools/hwchecks.py list --board <board>` for each board you used and
   read each check that the runs could have covered.
   - Delete a file only if the evidence meets every line of its Pass section.
     If it meets some, delete those lines and their steps and keep the rest.
   - The evidence is a logged run on the boards and equipment that the check
     names, not a mock run or a similar board.
   - When unsure, keep the file and say so in the PR.

   Steps 1 and 2 go in the same push as the last fix, or alone if there is none.
3. Update the `note` of each board you used in the local inventory: wiring,
   supplies and leftovers. Check it with `python tools/hil.py status --all`.
4. The PR description: tick the bench steps, add a results table (step,
   verdict, measurements, evidence path), the bench fixes with their
   tests, the deferred checks, and each closed check with the run that proved
   it. File the problems you noticed outside the
   PR and add them to its `Feedback:` line, in place of `none`
   (docs/agent-workflow.md, Feedback).
5. Push, then watch CI and fix failures as in docs/agent-workflow.md, Checks.
6. If a fix changed device behaviour, ask the user which review to run on
   it (docs/agent-workflow.md, Review). Name what was not rerun on the
   bench after a review fix.
7. If every required step passed, `python tools/pr.py ready <n>`, which runs CI on
   everything the change affects. Tell the user the
   results, what is deferred and the PR link. Then stop.
