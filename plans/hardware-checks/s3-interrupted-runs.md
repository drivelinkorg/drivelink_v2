---
title: S3 app write interrupted
boards: esp32s3
phase: hw_tests:T13b
---

## Run

With approval to flash: interrupt the runner during an app write, reset the board and run
`hil.py recover`.

## Pass

The bootloader falls back to the other slot. `hil.py recover` refuses, and the
[manual procedure](../../docs/bench.md#s3-recovery-by-hand) restores the board.
