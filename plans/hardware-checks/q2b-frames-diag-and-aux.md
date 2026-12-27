---
title: S3 aux link after the frame limit
boards: h723, s3-aux
phase: static_analysis:Q8
---

From Q2b (PR #495). `LinkSlave` now holds the cyclic reply state instead of building it on
the link task stack. The bootloaders, the S3 and H723 diag reporter (`task-stats`,
`diag-entries`, `CounterDelta`), and the F411 aux (SPI and I2C `steady`, `boot`, `hold`,
`update`, and bootloader stack watermarks) passed in PR #495 Part 2.

## Run

- H723 with the S3 aux running the Q2b image: `steady` of `aux_hil_bench.py`, with an
  encoder or closed-loop channel.

## Pass

- `steady` passes with no frame error, and the S3 aux's link task keeps more than 1 KB free.
