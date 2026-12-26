# Open hardware checks

One file is one open check: hardware work that a PR deferred because the bench
could not run it. `python tools/hwchecks.py list` shows them;
`--needs`, `--have`, `--board` and `--phase` filter (`--help`).

## Rules

- **Add** a file in the PR that defers the check. Name the phase that will run it
  if there is one. Extend an existing file when the new check runs in the same
  setup.
- **Close** a check by deleting its file in the PR that adds the pass to the
  [hardware log](../hardware-log.md). If only a part passed, delete that part.
- **Never write results here**: no verdicts, run IDs or measurements. They go in
  the log and the PR description. A line on why a check is open, or what an earlier
  attempt showed, may stand above `## Run`.
- **Board state isn't kept here** either:
  [`hil.py status --all`](../../docs/bench.md#board-state) reads it from the boards.
- A powered or wired check still needs the approvals in the
  [bench rules](../../docs/bench.md#hil-pin-approval).

## Format

```markdown
---
title: Physical servo motion and failsafe
boards: esp32s3
needs: servo
phase: aux_controller:12
---

Why it is open, or how to wire it (optional).

## Run

The command, equipment settings and what to observe.

## Pass

What must be true.
```

`boards` and `title` are required. `boards` and `needs` take the words in
`tools/hwchecks.py` (`BOARDS`, `NEEDS`). `boards` names every board that any part of
the check uses, together or in turn; without `needs` the boards and jumper wires are
enough. `list --have` shows the checks whose equipment is all on hand, with the
boards that are missing. `phase` is `<initiative>:<id>` from a `status.md`. The `docs` check runs
`python tools/hwchecks.py check`.

## Shared setups

### Powered motors

The first-run procedure for every powered motor: wheels off the ground, a
current-limited supply, a low duty cap and a hand on the power switch. Verify the
polarity in open loop before closing a loop. For floor runs, lower the wheels only
at the script's prompt. Restore the layout, settings and normal firmware
afterwards.

Use a fresh PowerShell session for each GUI command block, so its settings don't
carry over. The endpoint is the board's port.

### Pi UART and packages

One Pi 5 and one wiring serve all of these: 3.3 V TX and RX crossed to ESP RX 44
and TX 43, with a common ground. Disconnect the CH343's TX drive and disable the
Pi's serial console. The packages come from the
[Pi setup](https://drivelinkorg.github.io/drivelink_v2/pi/prepare/).

1. [pi-package-deploy](pi-package-deploy.md): install and reboot, then use that
   service for [pi-agent-discovery](pi-agent-discovery.md).
2. Stop the agent for [pi-uart-clock](pi-uart-clock.md) and the direct part of
   [pi-uart-baud](pi-uart-baud.md); start it with automatic baud for the agent part.
   Restore 921600 on GPIO 43/44.
3. Run the remove phase of `pi-package-deploy`, then
   [pi-apt-upgrade](pi-apt-upgrade.md) on the clean system. Keep that installation
   for the ROS checks and the later upgrade.

### Robot with ROS

Use the same Pi and installed agent, and a calibrated IMU
([bno055-calibration](bno055-calibration.md)) for orientation and yaw. The robot
stays on the stands until the first two pass:

1. [ros-state-on-stands](ros-state-on-stands.md), read-only.
2. [ros-commands-on-stands](ros-commands-on-stands.md), controlled motion.
3. [ros-robot-bringup](ros-robot-bringup.md), on stands and then on the floor.
