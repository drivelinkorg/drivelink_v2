---
title: Scope captures of the aux link cases
boards: h723, s3-aux, f411
needs: scope
---

The device checks of these cases passed; only the waveforms are missing. Captures from a new run count.

## Run

With the [H723 aux harness](../../docs/bench.md#h723-main-with-an-aux), capture
`hello`, `link-loss` and `watchdog` on each aux and bus, and `i2c-abort`,
`sda-held`, `sda-release` and `scl-held` on I2C. Fill out `wave.json` and validate
it with `aux_hil_bench.py --review <run>`
([evidence](../../docs/bench.md#evidence-review-and-restore)).

## Pass

`--review` accepts each run. For `hello` on SPI: `cyclic_us < packed_us < 1000`,
`hello_us > 0`, and the packed exchange fits within `effective_timeout_ms`.
