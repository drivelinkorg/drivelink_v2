---
title: S3 app write or layout test interrupted
boards: esp32s3
---

## Run

With approval to flash:

1. Interrupt the runner during an app write, reset the board and run
   `hil.py recover`.
2. Interrupt a run during a test that changes the layout.

## Pass

1. The bootloader falls back to the other slot. `hil.py recover` refuses, and the
   [manual procedure](../../docs/bench.md#s3-recovery-by-hand) restores the board.
2. The layout is restored, by the test within its 20 s grace or by the runner's
   repair. Record which.
