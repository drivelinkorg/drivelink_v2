---
name: hil-phase
description: Run the next HIL automation phase (plans/hil_automation/) from where the last session stopped, in the drivelink_v2 repo. Use when the user says to continue, resume or start the next HIL phase or sub-phase, names one (C1, C2, D, E ...), or invokes /hil-phase with no other prompt. Optional argument is the phase or sub-phase id; without one, take the next phase in plans/hil_automation/status.md.
---

# Run a HIL automation phase

The skill lives at `.claude/skills/hil-phase/SKILL.md` in this repo. Read that
file now and follow it as written; it is the only copy to edit. This stub
exists because a symlink checks out as a plain text file on Windows, where
`core.symlinks` is off.
