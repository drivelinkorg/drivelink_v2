---
title: Scheduled S3 nightlies
boards: esp32s3
phase: hw_tests:T6
---

## Run

Leave the bench free for three nights with the
[scheduled run](../../docs/bench.md#scheduled-windows-bench) enabled
(`HIL_NIGHTLY_ENABLED`). The [B1 gate](../hil_automation/phase-b1.md) has the details.

## Pass

Three consecutive scheduled runs (04:17 IST) execute the required tests, including
all 22 UART HIL cases, with valid evidence, stack marks and the normal image
restored. The GPIO pool and explicit OTA image cases may be deferred. A
firmware failure that the runner reports with all of this still counts. A busy,
missed or incomplete night, or a harness error, restarts the count.
