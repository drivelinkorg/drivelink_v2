---
title: Aux bus timing and faults measured by the fixture
boards: esp32s3, s3-aux
needs: fixture
phase: hw_tests:T17
---

T17 of `hw_tests` measures the time to safe outputs at the aux's pins, without decoding the bus
(hw_tests/D-76). The parts marked *no phase* stay open: decoded frames and the counted
clear pulses need a scope or an analyzer, and
the malformed reply goes to phase SIM12b of `simulation` and leaves this check once that test meets
simulation/D-5.

## Run

Qualify the fixture on clean baseline traffic at each chosen clock before using
its timestamps or injected faults. Keep the raw traces and the measured
resolution. [Cases](../../docs/bench.md#aux-bench-on-the-s3-main).

## Pass

- **Watchdog:** the last valid request timed to safe outputs. Each CS timestamp that the main
  reports matches its falling edge.
- **Wire timing** (*no phase*): cyclic and packed transfers decoded on both buses, the I2C
  HELLO duration measured, and the last valid request timed to the watchdog flag. SPI may
  show one stale reply after the trip.
- **PWM and servo:** unloaded servo command, stop and park timing on both
  buses, at the expected pulse widths. Enable and the watchdog-forced interval are captured
  through an explicit re-arm.
- **Reversal** (*no phase*): on SPI, the aux missed the selected zero-duty frame, and at least one
  full PWM period at zero is captured before DIR changes.
- **I2C recovery** (*no phase*): SDA held, SDA released during the clear, SCL held, and an
  abort with both lines high. Waits are bounded, there are at most nine clear
  clocks, STOP comes when the lines permit it, and cyclic traffic resumes. Record
  clear and reopen counts and recovery times.
- **Malformed peer reply** (`simulation` SIM12b): at each strap, a malformed completed reply and a
  healthy reply in the same recreation window. The healthy reply suppresses
  reopens and keeps cyclic traffic.
