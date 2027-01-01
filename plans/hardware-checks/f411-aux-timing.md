---
title: F411 aux link timing and faults measured by the fixture
boards: h723, f411, s3-aux
needs: fixture
phase: hw_tests:T17
---

T17 of `hw_tests` measures the time to safe outputs at the aux's pins, without decoding the bus
(hw_tests/D-76). The parts marked *no phase* stay open: the HELLO duration needs a scope, and the
malformed and cut replies go to phase SIM12b of `simulation` and leave this check once those tests meet
simulation/D-5.

## Run

`aux_hil_bench.py --main h723 --aux f411` with the [F411 on SPI](../../docs/bench.md#with-the-f411-aux-on-spi)
and [on I2C](../../docs/bench.md#with-the-f411-aux-on-i2c) at 0x30, the image
matching `--i2c-hz`, with the fixture capturing.

## Pass

- **I2C timing** (`hello`, `reset`, `watchdog`, `link-loss`): the criteria of
  [aux-fixture-timing](aux-fixture-timing.md) for the HELLO duration (*no phase*), the last
  valid request to safe outputs and the watchdog flag (*no phase*), and the servo's stop or
  park.
- **SPI `reject`:** the reserved pin refusal reports the rejected channel and
  reason and blocks ARM. Device-side ticks stay in budget against the matching
  `hello` baseline, with at most one record per code per second.
- **SPI `request-cut`:** as in
  [h723-aux-fault-injection](h723-aux-fault-injection.md).
- **Malformed peer reply** (`simulation` SIM12b) at 0x30, 0x31, 0x32 and 0x33 (`peer` with its malformed
  part).
- **Mid-reply cut** (`simulation` SIM12b) with the F411 and the S3 on one bus (`pair`): the F411's
  `partial` grows, its next reply starts at its first byte, both nodes return to
  clean cyclic and the other node loses no cycles.
