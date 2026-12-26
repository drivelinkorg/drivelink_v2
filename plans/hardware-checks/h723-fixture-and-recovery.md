---
title: H723 fixture suite
boards: h723
needs: fixture
phase: static_analysis:Q8
---

Also covers the components that [Q4](../static_analysis/phase-q4.md) moved.

## Run

`python tools/hil.py run --board h723 --suite fixture --confirm-pins`,
with per-run approval and the
[fixture harness](../../docs/bench.md#rp2350-hil-fixture-and-harness-v1).

## Pass

Every case passes and the normal image, layout and disarm are restored. Each
task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one. New since the last full runs:

- **Encoder:** both filter controls with the corrected decoder filter
  (multi_controller/D-156).
