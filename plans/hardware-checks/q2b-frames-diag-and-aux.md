---
title: Diag reporter and aux link after the frame limit
boards: esp32s3, h723, s3-aux, f411
phase: static_analysis:Q8
---

From Q2b (PR #495). Large buffers moved from task stacks into their owners: the entries of
a diag page and of a counter event into the reporter, and the cyclic state into the aux's
`LinkSlave`. The bootloaders' part and the diag task's stack ran in that PR's Part 2.

## Run

- ESP32-S3 and STM32H723: `task-stats` and `diag-entries` on the build before Q2b, then the
  `bare` suite, `diag-entries`, `events` while a counter moves, and `task-stats` on the new one.
- H723 with the F411 aux and with the S3 aux: `steady` of `aux_hil_bench.py`, with an encoder
  or closed-loop channel.

## Pass

- The diag pages list the same entries as before Q2b, and each counter event has the right
  delta and total.
- The `diag` task keeps more than 1,024 bytes free (static_analysis/D-48).
- `steady` passes with no frame error, and the aux's link task has more than 1 KB free.
