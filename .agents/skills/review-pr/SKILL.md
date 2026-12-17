---
name: review-pr
description: Review a DriveLink pull request against its plan, the repo's CLAUDE.md rules and its gate, and report ranked findings without changing anything. Use when the user or a workflow skill asks to review a PR (a phase PR, a promote PR, a one-off change), or invokes /review-pr with a PR number. Argument is the PR number or URL; without one, review the PR of the current branch.
---

# Review a PR

The skill lives at `.claude/skills/review-pr/SKILL.md` in this repo. Read
that file now and follow it as written; it is the only copy to edit. This
stub exists because a symlink checks out as a plain text file on Windows,
where `core.symlinks` is off.
