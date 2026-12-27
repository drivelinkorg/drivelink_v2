---
title: GUI plant identification on a motor
boards: esp32s3
needs: motor
---

## Run

In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `velocity` with working gains. The test commands `duty_sp` during the step. Set the minimum gain `K` for the motor. Optional settings are `DRIVELINK_GUI_BENCH_FROM`, `DRIVELINK_GUI_BENCH_DURATION` and `DRIVELINK_GUI_BENCH_APPLY=0`.

```powershell
$env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COMn'
$env:DRIVELINK_GUI_BENCH_IDENTIFY = '32:0'
$env:DRIVELINK_GUI_BENCH_TO = '0.2'
$env:DRIVELINK_GUI_BENCH_MIN_GAIN = 'K'
& '<path to gui_tune_tests.exe>' benchIdentify
```

Follow the [first-run procedure](README.md#powered-motors). Exercise the GUI's plant identification path, including the switch to `open_loop`, mode restoration, the return to zero and the FOPDT velocity fit. Apply the suggested gains and restore the originals. Stop another run mid-step and disarm. Manually check the tab, confirmation, Esc during a step and the speed choice.

## Pass

The mode reads `velocity` after each step and after Stop, and `duty_sp` reads zero. The gain K is positive and meets the specified minimum. The fit is usable, T and L are plausible for the motor, and timing is regular. The device finishes disarmed. In the manual check, Esc stops the motor immediately and restores the previous mode.
