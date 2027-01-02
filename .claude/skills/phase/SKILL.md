---
name: phase
description: Run the next phase of a DriveLink initiative (plans/<initiative>/, such as hil_automation or hw_tests) from where the last session stopped, from plan to a PR ready for review. Use when the user says to continue, resume or start the next phase or sub-phase of an initiative, names one (D, 9, C2b ...), or invokes /phase. Arguments are optional, the initiative then the phase id; without them, list the initiatives with `python tools/phases.py list` and ask.
---

# Run a phase

The shared rules are in
[docs/agent-workflow.md](../../../docs/agent-workflow.md): read its Hard
rules, Initiative folder, Branches, Checks, Feedback, Bench, Review and PR description
sections first, and follow them throughout. Where the root `CLAUDE.md`
differs, `CLAUDE.md` wins.

One session runs one phase or sub-phase, planned with the user before any
code, and stops when its PR is ready for review. It doesn't edit the user
guide (docs/agent-workflow.md, Hard rules); if the picked phase is a guide
phase, run the `guide` skill in this session instead. Otherwise don't read
the guide's human content: the code and the
[agent docs](../../../docs/README.md) are the sources.

## 1. Orient

1. `git fetch origin`. If the session sits on a branch with unrelated
   uncommitted work, stop and tell the user.
2. Pick the initiative: the argument, or ask from `python tools/phases.py list`.
   Read its `plans/<initiative>/workflow.md` (from `origin/<base>` with
   `git show` if the checkout is behind). If its state is `paused`, start
   only when the user says what it waited for is on hand.
3. Run `python tools/phases.py status <initiative>`. Pick the phase: the
   argument if one was given, otherwise the one under `Started:` (resume
   it), otherwise the first under `Next:`. If several qualify, ask which.
   If the phase depends on one that is `draft` or `ready`, stop and tell the
   user it waits for that merge. Dependencies the tool can't resolve, check
   by hand.
4. **Resuming:** find the draft PR (`python tools/pr.py find
   <branch_prefix>-phase-<id>`), read its description and the
   branch's commits, tell the user where it stands, and continue from the
   first unticked step.
5. **Branch:** switch to `<branch_prefix>-phase-<id>` (id lowercase) if it
   exists on origin and pull; otherwise create it from `origin/<base>` and
   say so.
6. Read only what the phase needs:
   - its roadmap section (the file `roadmap` in workflow.md names), with its
     Notes from earlier phases;
   - the sections of `design.md` it implements and the decisions they cite;
   - the PR descriptions of the phases it builds on (`handoffs.md` for those
     merged before 2026-12-14);
   - what workflow.md's Read section lists;
   - the code, docs, READMEs and `CLAUDE.md` files of the areas in scope,
     enough to plan concretely (paths, tests, generators, the checks in
     `docs/development.md`);
   - for a bench phase, `docs/bench.md`, the board state (`python
     tools/hil.py status --all`) and the deferred checks naming this phase
     (`python tools/hwchecks.py list --phase <initiative>:<id>`); the
     hardware log only for the rows it needs;
   - the facts workflow.md says to check: verify them against primary
     sources and say in the plan what was checked;
   - the open feedback there: `python tools/feedback.py list --path <path>`.

## 2. Plan with the user (approval point)

1. Ask the open questions in rounds: structure and files, interfaces and
   wire encodings, the test approach, the gate and bench steps, and what the
   roadmap notes flag. Show what the code says in each question.
2. **Size it** (docs/agent-workflow.md, Sizing). Over about 4000 changed
   lines, propose sub-phases with their scope, gate, exit criteria and
   ratings. Re-rate the phase.
3. **Bench:** see whether the phase
   [needs a bench run](../../../docs/development.md#when-a-pr-needs-a-bench-run). If it does, decide with the user
   whether the bench runs in this session or as Part 2 with `/bench-run` (docs/agent-workflow.md, Bench). Name the wired
   runs, which need the user's yes to the harness
   ([approvals](../../../docs/bench.md#approvals)); agreeing the plan isn't that yes.
4. Post a short plan summary (files, steps, tests, gate, bench runs, exit
   criteria, size) and build only after the user agrees.
5. **Plan commit:** write `plans/<initiative>/phase-<id>.md` once (steps with
   their tests, the gate (only what the affected CI jobs miss), bench runs,
   exit criteria; no checkboxes, no `Next:` line). Link it from the roadmap
   section. Set the phase's status row to `in progress` (add sub-phase rows if
   split) and run
   `python tools/phases.py sync <initiative> --write`. Record new decisions
   in `decisions/<phase>.md` using IDs `D-<phase>-<n>`, starting at 1 for
   that phase ([decision citations](../../../docs/agent-workflow.md#decision-citations)).
   Commit, push, and open a **draft PR** into `<base>`
   with the description template, the steps unticked.

## 3. Build

- Implement in plan order, committing in coherent steps. Pure logic gets
  native or unit tests in the same step. New components get a README;
  affected READMEs, Kconfig docs and `docs/` change in the same PR.
- Never hand-edit generated files: edit the definitions and run the
  generator. Third-party sources go into `vendor/` untouched, with a
  `vendor/MANIFEST` entry and a notices entry.
- Tick each finished step in the PR description. Push at the end of a step
  or when stopping. If the session stops mid-step, commit WIP, push, and say
  in the description what is half done.
- If the phase changes what a later scope assumes, edit that scope (and
  `design.md`), here or in a related initiative, in this PR. A finding a
  later phase must know goes in its roadmap section under Notes from earlier
  phases. Deferred work moves into a named later phase.

## 4. Check

1. Single tests, `quick` and CI as in docs/agent-workflow.md, Checks, with
   the rows and `ci:full` triggers in workflow.md's Gate. After a
   push, watch CI and fix failures as that section says.
2. Bench runs, or the reason why none is needed, as in docs/agent-workflow.md, Bench, and workflow.md's Bench
   and Extra rules. A required check that is blocked gets reported; a
   deferred one becomes a file in `plans/hardware-checks/`, with a named later phase if one
   will run it.

## 5. Finish

1. Complete the PR description: every step ticked, Validation, Handoff and
   deviations from the plan. File the problems you noticed outside the phase
   and write the `Feedback:` line (docs/agent-workflow.md, Feedback).
2. Ask the user which review to run (docs/agent-workflow.md, Review), run
   it, and fill in the Review section. Push the fixes.
3. If a Part 2 is planned, leave the PR a draft, add the label `ci:affected`
   (docs/agent-workflow.md, Checks) and tell the user to run
   `/bench-run <pr>` on the bench PC. Otherwise `python tools/pr.py ready <n>`, which
   starts the jobs a draft leaves out.
4. Tell the user what was built, the PR link, what to review and what is
   open. Then stop.
