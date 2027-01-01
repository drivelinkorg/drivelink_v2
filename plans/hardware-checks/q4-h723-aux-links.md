---
title: H723 with each aux after the layer moves
boards: h723, s3-aux, f411
phase: static_analysis:Q8
---

From [Q4](../static_analysis/phase-q4.md), which moved the clock, mutex, event, timer
and diagnostic sink between components (static_analysis/D-39). [Q7c](../static_analysis/phase-q7c.md)
split the function of the pin check that the F411 runs on each configuration
(static_analysis/D-72).

## Run

On the wired [H723 aux harness](../../docs/bench.md#h723-main-with-an-aux) without
driver supply, run `aux_hil_bench.py --main h723` with `--aux f411` on
SPI and on I2C at 400 kHz, and with `--aux s3-aux` on I2C at 400 kHz: `steady`, `hello`, `reset`
and `watchdog`. The S3 aux on SPI needs another harness and is part of
[h723-s3-aux-shared-runtime](h723-s3-aux-shared-runtime.md).

## Pass

- **`steady`:** no lost cycle in 10,000 and no loop overrun.
- **The other cases:** their device checks pass
  ([cases](../../docs/bench.md#running-a-case)).
- **F411:** its console answers and beats each second throughout. It accepts the configuration of
  every case, so the pin check still resolves every pin of the layout's modules.
- **Stacks:** each task keeps more than 1 KiB of free stack, and no stack mark is more than 256
bytes worse than its last logged one.
