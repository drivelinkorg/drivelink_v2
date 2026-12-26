---
title: Physical servo motion and failsafe
boards: esp32s3
needs: servo
---

Power the servo from an external 5 V current-limited supply that shares GND with
the board. Keep the horn unobstructed and check the pulse bounds before arming.
With a scope at hand, look for ringing on the pulse edges under load.

## Run

`python host/test/servo_smoke.py --cli <cli> --endpoint serial://COMn --modules real --confirm-first-run --pwm-pin P --min-us 1000 --max-us 2000` (with servo on an external 5 V current-limited supply sharing GND with ESP32-S3, horn unobstructed).

Confirm horn stays limp before ARM and on ARM before the first command; moves smoothly to center, limits, and under `max_speed` slew; `release` de-energizes the horn; `park` moves to `park_position`; watchdog timeout stops pulses in `stop_pwm` and holds `park_position` in `hold_park`.

## Pass

Smooth, glitch-free mechanical motion matching polarity and limits; safe failsafe behavior verified in both `stop_pwm` and `hold_park`.
