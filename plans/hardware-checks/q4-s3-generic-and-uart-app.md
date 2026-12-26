---
title: S3 generic image and UART HIL app after the layer moves
boards: esp32s3
phase: static_analysis:Q8
---

From [Q4](../static_analysis/phase-q4.md), which moved the clock, mutex, event, timer
and diagnostic sink between components (static_analysis/D-39).
The UART app links `link`, `rtos_util` and `os_base` without the core, so it tests the
shared clock and `rtos_util`'s mutexes and queues alone.

## Run

- `python tools/hil.py run --suite bare --generic`
- `python tools/hil.py run --suite nightly --only test_uart_comm`

## Pass

Every bare case passes on the generic image and every UART case passes. The r8-xip
image is restored. Each task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one.
