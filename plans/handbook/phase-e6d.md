# Engineering Handbook — Phase E6d plan

Clean up the agent docs under `host/`: every README and `CLAUDE.md` of the
libraries, the CLI, the agent, the GUI, the ROS packages, vdev and the test
tools, plus the GUI's design docs that sit beside them. 21 files, about
32,600 words. Design §9 and §10, decisions D-17, D-18, D-47 to D-51 and
D-58.

One session, no Part 2, no bench. The phase branches from `handbook-e6` and
its PR targets it (D-51). E6b, E6c and E6e run beside it: this phase edits
their files only to fix a link to a heading it renames. One PR, committed
by group of files.

## Rules of the cleanup

As in [phase-e6a.md](phase-e6a.md): the meaning stays (D-17), safety rules
may be reworded with their conditions, limits and ordering unchanged and
are listed old and new in the PR (D-47, D-50), one README per component in
short bullets and tables under stable headings (D-49), history and phase
IDs out (D-18), decision IDs qualified, a fact that disagrees with the code
fixed here. If the code looks wrong instead, that item stops and is
reported.

- A user decision recorded only in a rule ("user decision 2026-11-20")
  keeps its date: it has no ID, and the date says who may change it.
- Headings linked from outside `host/` keep their anchor, except those that
  carry a phase ID: "Motor controller smoke", "IMU smoke" and "OTA" of
  `host/README.md`. Their links change in the same commit.

## Steps

1. **Rules.** `host/CLAUDE.md` and the four below it (`agent`, `gui`,
   `libdrivelink`, `ros/drivelink_hardware`): the long bullets split by
   subject under headings, no phase IDs.
2. **Host overview and tests.** `host/README.md` (smoke headings without
   phase IDs, one heading per script, the links to them), the new
   `host/test/README.md` (purpose, map of the test programs, how each group
   runs), `host/test/bench/README.md` (complete module table) and
   `host/test/hil/README.md`. The index line, and the `pending` entry of
   `host/test` removed.
3. **vdev.** `host/vdev/README.md`: the complete type list with
   `controller.aux_cascade_pid`, every option.
4. **Libraries, CLI, agent.** `libdrivelink`, `config_yaml`, `cli`,
   `agent`.
5. **ROS.** `drivelink_hardware`, `drivelink_bringup`.
6. **GUI.** `host/gui/README.md` (headings without phase IDs), the
   `imu.i2c` panel, `SOURCES.md`, and the design docs (D-58).
7. **Record.** Every rewritten file read in full against its old text;
   every loss `compare` reports explained in the PR, with the removed
   sections, the reworded safety rules, the corrected facts and the words
   before and after.

## Gate

`python tools/agent_docs.py check` and `python tools/validate.py affected
--base origin/handbook-e6`. No `ci:full`: no code changes.

## Exit criteria

- No E6d entry in `pending`; the `docs` check passes.
- No phase ID or history narrative in the area's docs.
- Every token `compare` reports as lost has an explanation in the PR.

**Size:** about 4,000 changed lines; one PR by decision of the
orchestrating session. Ratings unchanged (D 5, I 6).
