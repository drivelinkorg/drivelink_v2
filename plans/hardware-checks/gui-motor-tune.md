---
title: GUI Tune and auto re-run on a motor
boards: esp32s3
needs: motor
---

## Run

In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `velocity` with working gains. Set the step `S` and minimum response `R` for the motor.

```powershell
$env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COMn'
$env:DRIVELINK_GUI_BENCH_TUNE = '32:0'
$env:DRIVELINK_GUI_BENCH_TARGET = '32:0:512'
$env:DRIVELINK_GUI_BENCH_RESPONSE = '32:0:257'
$env:DRIVELINK_GUI_BENCH_STEP = 'S'
$env:DRIVELINK_GUI_BENCH_MIN_RESPONSE = 'R'
$env:DRIVELINK_GUI_BENCH_GAIN = '32:0:32'
& '<path to gui_tune_tests.exe>' benchTune
```

Follow the [first-run procedure](README.md#powered-motors). Run a Tune step on `velocity_sp` through capture configuration, arm, START, TestgenDone and readback. Check metrics, return to zero and Stop mid-run. Raise `vel.kp` by 10% to trigger an auto re-run, then return it to its original value during a 3 s run to cancel and re-run. Stop and disarm. In the GUI, manually try a gain drag between runs, F5, Stop, Esc mid-run, a slider drag mid-run with Auto re-run enabled, A/B and Restore.

## Pass

A completed run has post-trigger samples, regular timing, response magnitude of at least R and a rise-time metric. `velocity_sp` reads zero after each run and after cancellation. Stop gives a stopped run. Auto re-run completes with the new gain, the canceled run is discarded, and `vel.kp` returns to its original value. The device finishes disarmed. In manual checks, Esc stops the motor immediately and marks the run with DISARM, while a gain drag stops the motor before the re-run.
