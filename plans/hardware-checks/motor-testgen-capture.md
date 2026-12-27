---
title: Test generator and capture on a motor
boards: esp32s3
needs: motor
---

## Run

`python host/test/testgen_smoke.py --cli <cli> --endpoint serial://COMn --modules real --confirm-first-run --pwm-pin P --dir-pin D --enc-a A --enc-b B --cpr C [--gear G --duty-cap 0.2 --probe-duty 0.1 --min-response R] --loop-rate 1000` (normal firmware)

Follow the [first-run procedure](README.md#powered-motors). Check for a positive step before the chirp, capture the generated input and response at 1 kHz, and verify STOP, hold, fresh-command handoff and watchdog cancellation.

## Pass

The positive response exceeds the supplied minimum. The step and chirp stay bounded, with regular capture and zero overruns. A fresh command takes over after STOP. The original layout and settings are restored.
