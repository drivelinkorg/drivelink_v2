---
title: ARM and ACK_FAULT at the monitor's stop gate
boards: esp32s3, h723
---

From the fix of issue 434 (ci_gate/D-32): the core waits out the disarmed monitor's sweep
instead of refusing an ARM or ACK_FAULT with Busy/`DisarmRaced` (42). The S3 was in use by
another run when the PR was made. One board is enough to close this check for that board; delete
the board that passed from `boards`.

## Run

On an unwired board, with the firmware and the host tools built from a commit that has the fix:

- S3: `python tools/hil.py run --suite bare-bench`. H723: `python tools/hil.py run --board h723 --suite bare`.
- Then, with the normal image and a layout that runs loop 0: `cmd-config 0 0` with the CLI, and 200
  times `arm`, `disarm`, `ack-fault`. Count every refusal with its detail. Restore the groups with
  `cmd-clear 0`, and leave the board disarmed.

## Pass

- The suite passes, with more than 1 KiB of free stack left in every task (`core_cfg` runs the wait).
- All 200 `arm` and all 200 `ack-fault` succeed. No Busy/`DisarmRaced`, as no other client is connected.
- Every `disarm` leaves the status at disarmed.
