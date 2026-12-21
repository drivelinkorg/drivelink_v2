---
name: change
description: Make a one-off DriveLink change outside any initiative - a bug fix, a small feature, a docs or tooling change - from plan to a PR ready for review, with the same rules and PR record as phased work. Use when the user asks for such a change and it is not a phase of an initiative under plans/, or invokes /change. Argument is a short description of the change.
---

# Make a one-off change

This file lives at `.claude/skills/change/SKILL.md`; `.agents/skills/change/SKILL.md`
is a stub that sends Codex and Antigravity here. The shared rules are in
[docs/agent-workflow.md](../../../docs/agent-workflow.md) (Hard rules,
Branches, Checks, Bench, Review, PR description). Where the root `CLAUDE.md`
differs, `CLAUDE.md` wins.

If the work is a phase of an initiative, use `/phase`. If it will take
several PRs, propose `/initiative` instead. If it is a guide update, use
`/guide`; otherwise leave the guide's pages alone and don't read its human
content (`guide/src/content/`, its diagrams, `guide/screenshots.json`): the
code and the [agent docs](../../../docs/README.md) are the sources
(docs/agent-workflow.md, Hard rules).

## 1. Orient

1. `git fetch origin`. Work on the session's branch, or branch from
   `origin/main`. If the session sits on unrelated uncommitted work, stop.
2. Read the code, READMEs and each `CLAUDE.md` along the paths the change
   touches, and the rows of
   [checks before a PR](../../../docs/development.md#checks-before-a-pr) for
   them. Changes to tool discovery, launch profiles or setup also follow the
   `drivelink-tooling` skill.
3. If an initiative's roadmap plans this work, tell the user and ask
   whether to run it as that phase instead.

## 2. Plan (approval point when it matters)

Agree a plan with the user before writing code when the change touches the
wire or a safety rule, drives hardware, changes more than about 300 lines,
or leaves a choice of approach. Ask in rounds (docs/agent-workflow.md, Hard
rules). A small, clear fix goes ahead without a plan round; say what you
will change.

## 3. Build and check

- Commit in coherent steps. Pure logic gets native or unit tests; affected
  READMEs and docs change in the same PR; generated files only through
  their generator.
- Local checks as in docs/agent-workflow.md, Checks; bench checks as in
  Bench when firmware behaviour on the device changes.
- If the change alters what an initiative's later phase assumes, edit that
  phase's roadmap scope or notes in this PR.

## 4. Finish

1. Push and open the PR into `main` with the PR description template: a
   short plan summary in place of the plan link, Steps, Validation, and a
   Handoff only if later work depends on it. Open it as a draft.
2. Ask the user which review to run (docs/agent-workflow.md, Review) and
   fill in the Review section.
3. `gh pr ready <n>`, without waiting for CI. Tell the user the PR link,
   what to review, what is left to CI and what is open. Then stop.
