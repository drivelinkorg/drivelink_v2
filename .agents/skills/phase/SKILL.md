---
name: phase
description: Run the next phase of a DriveLink initiative (plans/<initiative>/, such as hil_automation or aux_controller) from where the last session stopped, from plan to a PR ready for review. Use when the user says to continue, resume or start the next phase or sub-phase of an initiative, names one (D, 9, C2b ...), or invokes /phase. Arguments are optional, the initiative then the phase id; without them, list the initiatives with `python tools/phases.py list` and ask.
---

# Run a phase

The skill lives at `.claude/skills/phase/SKILL.md` in this repo. Read
that file now and follow it as written; it is the only copy to edit. This
stub exists because a symlink checks out as a plain text file on Windows,
where `core.symlinks` is off.
