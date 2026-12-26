---
title: F411 on USB alone after the layer moves
boards: f411
phase: static_analysis:Q8
---

From [Q4](../static_analysis/phase-q4.md), which moved the clock, mutex, event, timer
and diagnostic sink between components (static_analysis/D-35).
Q4's own bench part runs this as step B3. Q8 runs it only if B3 was left out.

## Run

Flash the current normal image with approval and watch the console for five minutes.
Then flash the [`hang` image](../../docs/bench.md#stm32f411-aux-black-pill).

## Pass

The console prints its identity, boot line and a heartbeat each second for five
minutes without a reset. With the `hang` image the watchdog resets the board again and
again. The normal image is restored. Each task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one.
