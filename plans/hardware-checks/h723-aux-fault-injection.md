---
title: H723 aux bus faults, request cut and teardown
boards: h723, s3-aux
needs: fixture
phase: hil_automation:E
---

The held-line cases passed their device checks with the F411; the waveforms and the rest are open.

## Run

With per-run approval, on the
[H723 aux harness](../../docs/bench.md#h723-main-with-an-aux): `sda-held`,
`sda-release`, `scl-held` and `request-cut` (on SPI and on I2C) of
`aux_hil_bench.py --main h723`, and the `steady` cases. Remove `bus.spi` and
`bus.i2c` on the bare board first, before wiring.

## Pass

- **`sda-held`:** `BusFault` and a `BusRecovered` record with the SDA low mask. A
  clear attempt takes at most 1 ms, issues no more than nine SCL pulses and shows
  no STOP while SDA is held.
- **`sda-release`:** one to nine SCL pulses and a STOP, both lines released in the
  recovery record, and the clear attempt takes at most 1 ms.
- **`scl-held`:** `BusFault` and a `BusRecovered` record with the SCL low mask. A
  clear attempt takes at most 1 ms and shows neither clear pulses nor STOP.
- **All three:** after release the controller reopens, cyclic traffic resumes and
  `BusFault` clears.
- **`request-cut`:** `LinkLost` disarms the H723, the aux falls back within the
  waveform limits that `aux_hil_bench.py` enforces, and cyclic traffic resumes
  disarmed after reconnection. On SPI, stale replies can still arrive on MISO
  during the cut.
- **Teardown:** removing `bus.spi` returns its CS pins to high impedance. I2C
  switches to open-drain AF before the unit is enabled, on startup and after
  recovery.
- **With an instrument:** the SPI RX-drain error path's EOT interrupt duration,
  the following exchange inside its loop budget, and the I2C call-to-START time
  against the 5 µs `kI2cCallToRequestUs`.
