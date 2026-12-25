---
name: promote
description: Sync a DriveLink initiative's integration branch with main, or promote it into main, through a PR. Use when an initiative works on an integration branch (its workflow.md base is not main) and the user says to sync it, take main into it, or promote or land it on main, or invokes /promote. Arguments are the initiative and optionally `sync` or `promote`.
---

# Sync or promote an integration branch

The shared rules are in [docs/agent-workflow.md](../../../docs/agent-workflow.md)
(Hard rules, Branches, Checks, Feedback, Review, PR description).

Never push to `main` or to the integration branch: both changes go through a
PR the user merges.

Don't read the guide's human content (`guide/src/content/`,
`guide/src/components/diagrams/`, `guide/screenshots.json`; docs/agent-workflow.md,
Hard rules), except to resolve a merge conflict in it. The code and the
[agent docs](../../../docs/README.md) are the sources.

## 1. Orient

1. `git fetch origin`. Read the initiative's `workflow.md`; its `base` is
   the integration branch. If `base` is `main`, there is nothing to do: say
   so and stop.
2. Run `python tools/phases.py status <initiative>`.
   - **Sync** (main into the branch): any time `main` has moved and a phase
     is about to start.
   - **Promote** (the branch into main): only when every phase row before
     the promote row is merged, every deferred check is recorded, and the
     user agrees. Name any phase that is not merged and stop.
3. Read the roadmap's promote section (its scope and gate) for a promote.
4. For a promote, list the open feedback for the paths its scope changes:
   `python tools/feedback.py list --path <path>`.

## 2. Build the PR

- **Sync:** branch `<branch_prefix>-sync-<yyyymmdd>` from
  `origin/<base>`, `git merge origin/main` (a merge, never a rebase of the
  shared branch). List the open feedback for the files in conflict, as in 1.4.
  Resolve conflicts by keeping both sides' intent; ask the user when the two
  sides disagree on behaviour. Build and test what the conflicts touched. PR into `<base>`.
- **Promote:** branch `<branch_prefix>-promote` from `origin/<base>`, after
  a sync if `main` has moved. Do what the promote scope lists (removing
  temporary CI filters, notes and branch-only switches). Set the promote
  row to `in progress` and run `python tools/phases.py sync <initiative>
  --write`. Set workflow.md's `base` to `main`, or its `state` to
  `finished` if no phase is left. PR into `main` with the `ci:full` label.
- Tests and CI as in docs/agent-workflow.md, Checks: single tests for the
  areas the conflicts touched, `quick` before the push, then Auto-fix where
  the app has it. Don't wait for CI.

## 3. Finish

1. Fill in the PR description: the merge base, the conflicts and how each
   was resolved, Validation, and for a promote what the promote scope
   removed. File the problems you noticed outside the PR and write the
   `Feedback:` line (docs/agent-workflow.md, Feedback).
2. Ask the user which review to run (docs/agent-workflow.md, Review) and
   fill in the Review section.
3. `python tools/pr.py ready <n>`. Tell the user the PR link and what to look at. Then
   stop.
