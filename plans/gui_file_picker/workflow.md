---
name: GUI file picker
prefix: FP
branch_prefix: gui_file_picker
base: main
roadmap: roadmap.md
state: active
---

# GUI file picker — Workflow

Run `/phase gui_file_picker [id]` under the
[agent workflow](../../docs/agent-workflow.md) on this PC (D-4). The FP0
row links the plans PR because its branch uses the `-plans` suffix.
`python tools/phases.py status gui_file_picker` resolves that PR and
unblocks FP1 after it merges.

## Read

- [Design](design.md), [GUI rules](../../host/gui/CLAUDE.md),
  [GUI design rules](../../host/gui/design.md) and the relevant workflows in
  the [GUI README](../../host/gui/README.md).
- FP2: the [IMU panel README](../../host/gui/modules/imu.i2c/README.md).
  FP3: the packaging rules in [host/CLAUDE.md](../../host/CLAUDE.md#distribution);
  use [drivelink-tooling](../../.claude/skills/drivelink-tooling/SKILL.md)
  for changes to setup or toolchain callers.

## Extra rules

- Keep `SafetyKeys`, the shell's DISARM path and the image-picker ARM
  inhibit authoritative. Preserve the focused-picker Escape exception
  (D-2); ask before changing any safety rule.
- New workflows use the shared picker. Keep file contents and device
  requests with the workflow that owns them. Do not add a Qt module or
  platform dependency unless the phase demonstrates the need.

## Facts to check

- FP1: record Qt 6.10/6.12 behavior of the chosen model, native path/URL
  round-trips, missing/slow storage and picker child focus on both targets.
  Use deterministic delays in tests; actual slow or missing storage case
  results go in the PR.
- FP2 and FP3: check name/suffix behavior, lock predicates, request ownership
  and package imports against the current code before moving each caller.

## Gate

- Use affected Windows and Linux host/GUI CI and the phase's checks in
  the [roadmap](roadmap.md). Screenshots and offscreen events complement real
  desktop focus, scale and drag-and-drop checks. Use vdev for device
  actions and simulate blocking storage in regression tests. No planned
  `ci:full` trigger.

## Bench

Host GUI work only, with vdev verification; no planned physical-board
step. Any change in scope that changes firmware behavior follows the root
bench rules.

## Related initiatives

- [Static analysis](../static_analysis/roadmap.md) Q5b, Q6a and Q7a can
  affect the GUI backend or its checks. Use their landed rules and
  coordinate if they edit the same files. No phase dependency.
- [IMU I²C](../imu_i2c/roadmap.md) owns the sensors and Apply behavior.
  This initiative changes the calibration panel's local file selection and
  I/O path only.
