---
title: F411 I2C held lines after the I2C master change
boards: h723, f411
phase: hw_tests:T15
---

The H723 I2C master now resets its unit when BUSY is set before a START; these cases last ran before that.

## Run

`aux_hil_bench.py --main h723 --aux f411 --transport i2c` at 400 kHz: `sda-held`,
`sda-release`, `scl-held` and `i2c-abort`. Record `UnitResets` and `Timeouts`
before and after.

## Pass

The held lines raise and clear `BusFault`, and cyclic traffic resumes in each case.
