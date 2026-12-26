---
title: S3 main with the S3 aux on both buses
boards: esp32s3, s3-aux
phase: hil_automation:E
---

This pair last ran before the bus backends moved, before aux link v3 and v4 and
before the aux images changed to `-Os`.

## Run

Matching main and aux images, the driver supply off and the outputs unloaded.
Delete `aux_controller/targets/esp32s3/build/*/sdkconfig` before building and
confirm `CONFIG_COMPILER_OPTIMIZATION_SIZE` in each build's `config/sdkconfig.h`.

Run `aux_hil_bench.py` ([cases](../../docs/bench.md#aux-bench-on-the-s3-main)) on
SPI at 10 MHz and 1 kHz, and on I2C at 100 kHz and 50 Hz: `steady`, `reset`,
`watchdog`, the servo cases, an absent I2C peer, SDA held and SCL held. Repeat
`steady` on an `-Og` aux build of the same commit in the same session.

## Pass

- **Steady:** 10,000 clean exchanges on each bus with zero unexpected losses and
  overruns. Each aux reports the matching board ID and table CRC-32 and starts
  the requested units.
- **Reset and watchdog:** a disarmed reset recovers cyclic; the watchdog latches;
  the unloaded pads show the expected servo pulses.
- **Absent peer:** its aborts count while a healthy peer keeps exchanging without
  losses. Clear and reopen counts don't change.
- **Held lines:** each raises the bus fault and bounded clear attempts. After
  release the controller reopens, takes its peers back and resumes cyclic.
- **SPI teardown** with a transfer pending: the bus starts and exchanges again.
  With the fixture, each reported CS timestamp matches its falling edge.
- **Stacks and time:** both aux tasks keep more than 1 KiB free, and the link
  task's longest service at `-Os` is no longer than at `-Og`.
