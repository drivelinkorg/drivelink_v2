---
title: Private two-board bench dispatch
boards: esp32s3, h723
phase: hw_tests:T6
---

## Run

Dispatch `hil.yml` from the
[control repository](../../docs/bench.md#scheduled-windows-bench) for both boards, once
its workflow for two boards is on that repository's `main`.

## Pass

The private summary accounts for both boards and the reports name the same tested
SHA. The normal app and saved configuration are restored on both.
