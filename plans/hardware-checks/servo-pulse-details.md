---
title: Servo pulses that the fixture doesn't measure
boards: esp32s3
needs: scope
---

`test_fixture_servo` measures frequency, pulse width, the low output after DISARM and
`hold_park`. No servo is connected here. Ask before driving the pin.

## Run

`python host/test/servo_smoke.py --cli <cli> --endpoint serial://COMn --modules real
--no-servo --pwm-pin P --pwm-freq 50` on normal firmware, with the instrument on pin
P. Capture the pulses with `trim` set, with `invert` set, after `release`, on
`ConfigInvalid`, on `DriverFault` if one can be provoked, and on the first command
after the output stopped.

## Pass

Pulse widths are within ±3 µs of `applied_pulse_us` with `trim` and with `invert`.
After `release` and on each fault the output stays low without glitches, and the next
command resumes clean pulses.
