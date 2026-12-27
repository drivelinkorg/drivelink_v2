---
title: Powered motor over the PWM frequencies and encoder filters
boards: esp32s3
needs: motor, scope
---

The HIL fixture covers the unloaded pins (`test_fixture.py`). Open here: the powered motor, and DIR on a real driver.

## Run

Use the command of [motor-smoke-stall](motor-smoke-stall.md) with `--pwm-freq F --glitch-ns N` on normal firmware. Cover F 5000, 20000 and 100000 Hz within the driver's rating, and N 0, 1000 and 10000 ns. Then, with the motor supply off and a scope on PWM and DIR, use the same real pin arguments with `--loop-rate 2000 --pwm-freq 5000 --no-motor` for reversal, and separately with `--no-motor --freq-check`.

Follow the [first-run procedure](README.md#powered-motors) and check tracking and stop at each setting. Measure PWM frequency and duty at the pin, and observe DIR against the PWM pulses on a reversal.

## Pass

Tracking and stop meet the criteria of [motor-smoke-stall](motor-smoke-stall.md) at every tested frequency and at filter settings 0 and 1000 ns. At 10000 ns the encoder loses no counts while edges stay over 10 µs apart. Measured frequency is within 1% of the requested value and DIR never changes during a PWM pulse on a reversal.
