---
name: initiative
description: Start a new multi-phase DriveLink initiative - agree its design, decisions and phases with the user, write its plans/<name>/ folder (design, decisions, roadmap, status, workflow) and open the plans PR. Use when the user wants to plan a large piece of work that will take several PRs, says to start or plan a new initiative, effort or roadmap, or invokes /initiative. Argument is an optional working name.
---

# Start an initiative

The shared rules and the folder format are in
[docs/agent-workflow.md](../../../docs/agent-workflow.md): read it all first.
Where the root `CLAUDE.md` differs, `CLAUDE.md` wins.

The result is phase 0: a PR that adds `plans/<name>/` and nothing else,
except edits to other initiatives' roadmaps when this one changes what they
assume. No code is written in this skill.

## 1. Scope

1. `git fetch origin`. Ask the user for the goal, what is out of scope, the
   hardware and time limits, and who runs the phases (this PC, cloud
   sessions, the bench PC).
2. Read what the goal touches: the code, READMEs and `CLAUDE.md` files of
   those areas, `docs/architecture.md`, the existing initiatives
   (`python tools/phases.py list`) and their roadmaps where they overlap.
   Note facts the design will rely on that need a primary source. List the
   open feedback there: `python tools/feedback.py list --path <path>`.
3. Agree a folder name (snake case; it is the branch prefix) and a phase id
   prefix. Branch `<name>-plans` from `origin/main` (or the session's own
   branch).

## 2. Decide (approval points)

1. For a large design, write the agenda in `planning.md`: the areas to
   settle, each `open`, `partly` or `decided`, with the questions in each.
   Commit it on the branch so a later session can continue the discussion.
2. Work through the areas with the user, a round of at most 4 questions at
   a time, options first and the recommendation first among them. Record
   each answer as `D-<n>` in `decisions.md` (what was decided, why, and what
   it replaces).
3. Check the facts against primary sources and record them in `design.md`
   with their source.
4. Ask before any decision that changes the wire or a safety rule.

## 3. Write the folder

Following docs/agent-workflow.md, Initiative folder:
- `design.md`: what gets built, citing the decisions.
- `roadmap.md`: one section per phase with Scope, Depends on and Gate. Size
  each phase (about 4000 changed lines at most) and order them so phases
  without dependencies on each other can run in parallel. A phase is
  implementation or guide work, never both; plan a guide phase only where
  new pages must land at a given point, otherwise leave the guide to
  `/guide` on demand.
- `status.md`: the header and the phase table with ratings; phase 0's row
  `in progress`, the others `planned`.
- `workflow.md`: the front matter and only what differs from
  docs/agent-workflow.md (reads, extra rules, facts, gate rows and
  `ci:full` triggers, bench, related initiatives).
- Add the initiative to the root `CLAUDE.md`'s "Read for the task" table.
- Mark `planning.md` frozen, if there is one.

Post a summary (phases with scope, dependencies, ratings; the decisions)
and change what the user asks before opening the PR.

## 4. Finish

1. Run `python tools/phases.py status <name> --offline` and `python
   tools/validate.py quick` (the docs links). Commit, push, open the PR
   into `main` with the PR description template: Steps are the folder
   files, Validation names the checks, Handoff names the first phases ready
   to start. File the problems you noticed that the initiative won't cover, and
   write the `Feedback:` line (docs/agent-workflow.md, Feedback).
2. Ask the user which review to run (docs/agent-workflow.md, Review) and
   fill in the Review section.
3. `python tools/pr.py ready <n>`. Tell the user the PR link and the first phase to run
   with `/phase <name>` once it merges. Then stop.
