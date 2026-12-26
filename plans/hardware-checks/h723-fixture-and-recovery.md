---
title: H723 fixture and recovery suites
boards: h723
needs: fixture
phase: static_analysis:Q8
---

Also covers the components that [Q4](../static_analysis/phase-q4.md) moved.

## Run

`python tools/hil.py run --board h723 --suite nightly-recovery --confirm-pins`,
with per-run approval and both the
[fixture harness](../../docs/bench.md#rp2350-hil-fixture-and-harness-v1) and the
[recovery wiring](../../docs/bench.md#h723-recovery-through-the-fixture).

## Pass

Every case passes and the normal image, layout and disarm are restored,
also after the update and the rollback. Each task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one. New since
the last full runs:

- **Encoder:** both filter controls with the corrected decoder filter
  (multi_controller/D-156).
- **`erased_app_hold`:** two NRSTs 0.8 s apart, after the 0.5 s window, leave the
  loader on 2 blinks with no ROM DFU device.
- **`startup_hold[hang]`:** the hold returns at least 8 s after the window (three
  watchdog starts of about 4 s).
- **`rollback_reset`:** both points, with the current loader.
