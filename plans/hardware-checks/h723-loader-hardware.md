---
title: H723 loader behaviour only the bench shows
boards: h723
phase: hw_tests:T13b
---

## Run

Unloaded and pinless, with approval for each flash
([startup images](../../docs/bench.md#startup-test-images)). Check, on the loader:

- reads with the ECC guard on, the hardware CRC, erase timing with the IWDG
  refreshed, the DWT cycle counter on the M7, and the NOR at 21.3 MHz on HSI;
- standalone BOOT0 recovery, and the K1 hold into ROM DFU;
- the `late-start` and `tim5-stall` images;
- a reset during the NOR scratch erase, NCS, WP# and HOLD#, and a littlefs
  compaction.

## Pass

Each check behaves as the
[target README](../../firmware/targets/stm32h723/README.md) describes, and the
board ends on the normal image with its saved layout. A software CRC fallback only
costs time: record it.
