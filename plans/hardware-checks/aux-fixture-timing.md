---
title: Aux bus timing and faults measured by the fixture
boards: esp32s3, s3-aux
needs: fixture
phase: hil_automation:E
---

## Run

Qualify the fixture on clean baseline traffic at each chosen clock before using
its timestamps or injected faults. Keep the raw traces and the measured
resolution. [Cases](../../docs/bench.md#aux-bench-on-the-s3-main).

## Pass

- **Wire timing and watchdog:** cyclic and packed transfers decoded on both buses,
  the I2C HELLO duration measured, and the last valid request timed to safe
  outputs and to the watchdog flag. SPI may show one stale reply after the trip.
  Each CS timestamp that the main reports matches its falling edge.
- **PWM and reversal:** unloaded servo command, stop and park timing on both
  buses, at the expected pulse widths. On SPI, the aux missed the selected zero-duty frame, and at least one
  full PWM period at zero is captured before DIR changes. Enable and the
  watchdog-forced interval are captured through an explicit re-arm.
- **I2C recovery:** SDA held, SDA released during the clear, SCL held, and an
  abort with both lines high. Waits are bounded, there are at most nine clear
  clocks, STOP comes when the lines permit it, and cyclic traffic resumes. Record
  clear and reopen counts and recovery times.
- **Malformed peer reply:** at each strap, a malformed completed reply and a
  healthy reply in the same recreation window. The healthy reply suppresses
  reopens and keeps cyclic traffic.
