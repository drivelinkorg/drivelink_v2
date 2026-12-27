---
title: H723 Core loop starvation and startup tests
boards: h723
phase: hw_tests:T5
---

## Run

In the crash image, stall a priority-1 pinless loop on the unloaded, disarmed
board. Then rerun the `crash`, `selftest` and `starve`
[startup tests](../../docs/bench.md#startup-test-images) on a current build.

## Pass

Exactly one IWDG reset, that loop's task name in `crash-record`, and stable uptime
after recovery. The startup tests give their documented LED codes and records.
