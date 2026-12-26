---
title: S3 fixture suite beside the H723 harness
boards: esp32s3
needs: fixture
---

The suite last passed before the H723 harness was wired to the same Pico.

## Run

`python tools/hil.py run --suite fixture` with the S3 on the
[harness](../../docs/bench.md#rp2350-hil-fixture-and-harness-v1) and the H723's
fixture wiring in place too.

## Pass

All nine fixture cases pass and the normal image, layout and disarm are restored.
