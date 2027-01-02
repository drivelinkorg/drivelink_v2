---
name: review-pr
description: Review a DriveLink pull request against its plan, the repo's CLAUDE.md rules and its gate, and report ranked findings without changing anything. Use when the user or a workflow skill asks to review a PR (a phase PR, a promote PR, a one-off change), or invokes /review-pr with a PR number. Argument is the PR number or URL; without one, review the PR of the current branch.
---

# Review a PR

The shared rules are in [docs/agent-workflow.md](../../../docs/agent-workflow.md).

The review is read-only: don't commit, push, comment or edit the PR unless
the user asks. Report the findings; the author session fixes them with the
user's agreement.

Don't read the guide's human content (`guide/src/content/`,
`guide/src/components/diagrams/`, `guide/screenshots.json`; docs/agent-workflow.md,
Hard rules), unless the PR changes the guide. The code and the
[agent docs](../../../docs/README.md) are the sources.

## 1. Gather

1. `python tools/pr.py view <n>` (state, branches, commits, files, description)
   and `python tools/pr.py diff <n>`. Check out the head branch only in a
   worktree with no work of its own; otherwise read files with
   `git show <head>:<path>`.
2. Read the plan the description links (`plans/<initiative>/phase-<id>.md`),
   the phase's roadmap section and the initiative's `workflow.md`. For a
   `/change` PR, the plan is the summary in the description.
3. Read each `CLAUDE.md` along the paths of the changed files, and the
   READMEs of the components changed.
4. Read the CI result (`python tools/pr.py checks <n>`) and the Validation section.

## 2. Check

Rank each finding: **blocking** (a bug, a broken rule, a missing required
check), **should fix**, or **nit**. Give the file and line, what goes wrong
and in what case. Verify before reporting: read the code around it, and drop
a finding you can't show.

- **Correctness.** Bugs in the diff: logic, edge cases, concurrency and
  real-time paths, error handling, resource limits (stack, heap, flash), wire
  encodings. For a large diff, run `/code-review high` on it, or review it
  file by file.
- **Plan.** Every plan step is done or named as a deviation; nothing outside
  the plan without a reason; the gate and exit criteria are met.
- **Repo rules.** Generated files changed only through their generator; a
  wire change bumps its version and updates firmware, host and
  `docs/protocol/` together; one `VERSION`; new components have a README and
  affected READMEs and docs changed; pure logic has native tests; nothing
  named `aux`; no retired legacy names; safety and wire changes were asked
  about (the initiative or phase decision log records them).
- **Checks.** Every selected CI job passed: `CI passed` on a ready PR into
  `main`. `Draft checks` covers only the quick jobs. The description
  names which tests ran locally. `ci:full` is set where the rules or workflow.md say so.
  No local suite is required, so a missing one is no finding.
- **Duplication.** Read the `tools/dup/baseline.yaml` part of the diff
  (`git diff <base>...<head> -- tools/dup/baseline.yaml`). Report every
  copy the PR adds to the baseline and every entry whose category changes:
  these are copies the PR keeps on purpose. Check each new or changed entry's
  category against the table in
  [Duplication gate](../../../docs/development.md#duplication-gate-toolsduppy)
  and its fields: `reason` for every category, `measurement` for
  `per-mcu-hot-path`, the document section for `hardware-sequence`,
  `issue` and `expires` for `temporary`.
  A reason that only restates the category is a should-fix. A copy that
  could be shared at little cost is a should-fix even with a valid
  category. Entries that only `update` refreshed (files, keys, tokens)
  need no comment.
- **Bench.** A PR that changes firmware without a run meets the
  [rule](../../../docs/development.md#when-a-pr-needs-a-bench-run): run `python tools/hil.py list --changed` on it, and
  check by hand the lines it names under rule 3 and the comparison under rule 4. A run that is missing is
  blocking. A new file in a free area that holds boot, update or safety code belongs in a `safety` area of
  `tools/hilrun/areas.toml`. An area gets `free` only with the user's yes, its proofs, and no full bench run due. Runs logged in `plans/hardware-log.md` with evidence paths.
  Deferred checks as files in `plans/hardware-checks/` with pass criteria and,
  if one will run them, a named phase; the file of a passed check deleted. Fixes after the bench are named as not
  rerun.
- **Feedback.** The description has the `Feedback:` line
  (docs/agent-workflow.md, Feedback); a missing one is a should-fix. So is
  feedback, as defined there, that the description names but the line doesn't
  cover: not filed, queued or printed below it. A security finding in public
  text is blocking: say where it is, and don't repeat it in a comment.
- **Record.** The description has Steps, Validation, Review and Handoff.
  No progress ticks or `Next:` lines in the repo. Status rows change only as
  docs/agent-workflow.md says. Notes for later phases sit in their roadmap
  sections, and scope changes to later phases are named.

## 3. Report

Return the findings ranked, blocking first, each with file:line, the
failure case and a suggested fix, then one line per area checked with no
findings. When run as a subagent, return the report as the result. When
run in its own session, show it, and post it as one PR comment only if
the user asks.

Problems you noticed outside the PR are not findings. As a subagent, list them
separately and file nothing; in your own session, file them and name them in the
closing message (docs/agent-workflow.md, Feedback).
