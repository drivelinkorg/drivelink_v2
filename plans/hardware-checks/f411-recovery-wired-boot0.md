---
title: F411 ROM recovery with BOOT0 wired
boards: h723, f411
phase: aux_controller:12
---

## Run

Wire the H723's `boot0` to the F411's BOOT0 with a pull-down. Run
`aux_hil_bench.py --case recover` ([case](../../docs/bench.md#f411-recovery-case)) on
SPI and on I2C with nobody at the button.

## Pass

The F411 enters its ROM bootloader each time and starts its own firmware after the
recovery. `boot0` is low at every other time, also while the main reboots.
