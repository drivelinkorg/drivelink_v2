---
title: HIL runner recovery on the H723
boards: h723
phase: hw_tests:T13b
---

## Run

With approval, unloaded and pinless, the H723 lock held. Before the first run, set `wired = false` in the
inventory for the harness that holds the H723, so `hil.py recover` can't send the double NRST itself. A
change after a run has started makes `recover` refuse. Keep the ST-Link off the H723, or `recover` rescues the board
over it.

1. Flash a startup-test image so that a run must reflash `normal`, stop the runner
   during `flash-app` and power-cycle the board. Run `hil.py recover`, press K1,
   and run it again.
2. Find the startup-test image (`hang`, `starve` or `tim5-stall`) that keeps USB
   enumerated without answering. Run `hil.py recover` under a recovery record that
   names a write.
3. With a recovery record present, upload with `--no-confirm` and run
   `hil.py recover`. Then recover after an upload that fails partway.

## Pass

1. The loader holds at 2 blinks with no USB and never starts a partial image.
   `recover` stops with the K1 guidance and keeps the record. After K1 it flashes
   over the UID's DFU serial, verifies the image, layout, settings and disarm, and
   clears the record.
2. `recover` stops with "enumerates but does not answer" and keeps the record. K1,
   or BOOT0 with NRST, then lets it finish. If every image ends in a loader hold
   instead, record that.
3. It refuses while the board waits for confirmation. After the failed upload it
   restores over OTA in the slot the board reports confirmed.
