---
title: S3 fixture suite beside the H723 harness
boards: esp32s3
needs: fixture
phase: static_analysis:Q8
---

The suite last passed before the H723 harness was wired to the same Pico, and
before [Q4](../static_analysis/phase-q4.md) moved the clock, mutex, event, timer and
diagnostic sink between components.

## Run

`python tools/hil.py run --suite fixture` with the S3 on the
[harness](../../docs/bench.md#rp2350-hil-fixture-and-harness-v1) and the H723's
fixture wiring in place too.

## Pass

All nine fixture cases pass, the watchdog and stall cases included, and the normal image, layout and disarm are restored.
Each task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one.
