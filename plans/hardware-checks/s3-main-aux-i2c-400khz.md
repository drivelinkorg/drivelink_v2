---
title: S3 main with an aux on I2C at 400 kHz
boards: esp32s3, s3-aux
needs: pull-ups
phase: hw_tests:T12
---

Without external pull-ups the bus lost 1,627 of 10,268 exchanges.

## Run

`aux_hil_bench.py` on I2C at 400 kHz and 100 Hz with external pull-ups and the
normal harness: `steady`, an absent peer at each strap, an armed reset and the
unloaded servo fallback. Rerun each timed fixture case whose result depends on
the nominal rate.

## Pass

10,000 clean exchanges with zero overruns, a clean absent-peer window for each
strap, and nominal armed reset and servo fallback.
