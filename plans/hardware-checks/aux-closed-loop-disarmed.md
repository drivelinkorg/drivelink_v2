---
title: Aux closed loop, disarmed, full telemetry
boards: esp32s3, h723, s3-aux, f411
phase: aux_controller:12
---

Older builds passed with the H723: the S3 aux on both buses and the F411 on SPI.
The 10,000-exchange window with the S3 main never ran.

## Run

`aux_hil_bench.py --case closed-loop` as in
[Disarmed closed loop](../../docs/bench.md#disarmed-closed-loop), for each pair:

| Pair | Runs |
|---|---|
| S3 main and S3 aux | SPI at 10 MHz and 1 kHz, I2C at 100 kHz and 50 Hz, each with `--stack-bytes` 4096 and 3072 |
| H723 and S3 aux | The same |
| H723 and F411 | `--transport spi` at 4096, and `--i2c-hz 100000` on the `i2c_100khz` image |

With the H723, wire and declare the [motor roles](../../docs/bench.md#motor-roles).
On I2C the script sets the H723's `bus.i2c` `timeout_ms` to 20, because the full
exchange takes about 14.4 ms.

## Pass

The [pass criteria](../../docs/bench.md#disarmed-closed-loop) of the case, no growth
of the I2C `Timeouts` counter, and a meter reads all four motor and encoder lines
low afterwards.
