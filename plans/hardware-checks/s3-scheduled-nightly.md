---
title: Scheduled S3 nightlies
boards: esp32s3
---

## Run

Leave the bench free for three nights with the
[scheduled run](../../docs/bench.md#scheduled-windows-bench) enabled.

## Pass

Three consecutive scheduled runs (04:17 IST) execute the required tests, including
all 22 UART HIL cases, with valid evidence, stack marks and the normal image
restored. The GPIO pool and explicit OTA image cases may be deferred. A busy,
missed or incomplete night restarts the count.
