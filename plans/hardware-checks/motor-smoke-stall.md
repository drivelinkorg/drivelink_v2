---
title: Motor smoke, tracking and deliberate stall
boards: esp32s3
needs: motor
---

## Run

`python host/test/motor_smoke.py --cli <cli> --endpoint serial://COMn --modules real --confirm-first-run --pwm-pin P --dir-pin D --enc-a A --enc-b B --cpr C [--gear G] [--duty-cap 0.2] [gains/targets/tolerances]`, normal firmware (25 kHz PWM, 1000 ns filter). Run that baseline once, then the same with `--stall` on a `CONFIG_CORE_BENCH_CRASH=y` build (flash the normal firmware afterwards).

Follow the [first-run procedure](README.md#powered-motors). Check encoder polarity in open loop before entering closed loop, then verify velocity and position tracking, watchdog force and longest tick. The `--stall` run stalls the control loop for 2 s in velocity mode.

## Pass

Polarity is positive, tracking is within the specified tolerances and the normal run has zero overruns. The watchdog trip sets `forced` and zero applied duty, and the encoder moves at most 2 counts in 0.5 s. The stall raises Fault/LoopStalled and the encoder moves at most 25% of its free run at the pre-stall speed. After the stall, `forced` is set and duty is zero. The stall counts toward overruns.

The controller accepts a fresh velocity command. From 5 s after it, position
change over at least 1 s of host monotonic time gives averages within
`--velocity-tolerance` of `--velocity-target` (default 2 ± 0.5 rad/s) for 1 s,
and the position stays within `--position-tolerance` of its target (default
0.15 rad) for 1 s.
