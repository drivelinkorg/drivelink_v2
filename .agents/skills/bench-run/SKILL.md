---
name: bench-run
description: Run a DriveLink PR's bench steps on the bench PC (a phase's Part 2, B0, B1 ...), push the fixes they need, and record the results in the PR, the hardware log and the open hardware checks. Use when the user says to run the bench part, Part 2 or the hardware checks of a PR, or invokes /bench-run. Argument is the PR number; without one, use the PR of the current branch.
---

# Run a PR's bench steps

The skill lives at `.claude/skills/bench-run/SKILL.md` in this repo. Read
that file now and follow it as written; it is the only copy to edit. This
stub exists because a symlink checks out as a plain text file on Windows,
where `core.symlinks` is off.
