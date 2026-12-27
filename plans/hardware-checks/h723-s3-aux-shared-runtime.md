---
title: H723 with the S3 aux on the shared aux runtime
boards: h723, s3-aux
phase: aux_controller:12
---

## Run

`aux_hil_bench.py --main h723` on the
[wired harness](../../docs/bench.md#with-the-s3-aux): `hello` and `reset` on SPI,
and `link-loss` and `watchdog` on SPI and I2C.

## Pass

The device checks of each case pass
([cases](../../docs/bench.md#running-a-case)): reset recovers cyclic with a new
session ID and at most one record per code per second, link loss disarms the H723
and clears, and the watchdog latches until an explicit re-arm.
