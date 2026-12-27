---
title: Scope captures of the aux link cases
boards: h723, s3-aux, f411
needs: scope
phase: hw_tests:T17
---

The device checks of these cases passed; only the waveforms and
two H723 timings are missing. Captures from a new run count.

## Run

With the [H723 aux harness](../../docs/bench.md#h723-main-with-an-aux), capture
`hello`, `link-loss` and `watchdog` on each aux and bus, and `i2c-abort`,
`sda-held`, `sda-release` and `scl-held` on I2C. Fill out `wave.json` and validate
it with `aux_hil_bench.py --review <run>`
([evidence](../../docs/bench.md#evidence-review-and-restore)).

## Pass

`--review` accepts each run. For `hello` on SPI: `cyclic_us < packed_us < 1000`,
`hello_us > 0`, and the packed exchange fits within `effective_timeout_ms`.

On the H723 also: after an SPI RX-drain error, the EOT interrupt's duration leaves
the following exchange inside its loop budget, and the I2C call-to-START time stays
within the 5 µs `kI2cCallToRequestUs`.
