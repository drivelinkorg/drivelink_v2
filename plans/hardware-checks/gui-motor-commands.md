---
title: GUI manual commands on a motor
boards: esp32s3
needs: motor
---

## Run

In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware with controller `32:0` in `open_loop`. Set the minimum response `R` for the motor.

```powershell
$env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COMn'
$env:DRIVELINK_GUI_BENCH_INPUT = '32:0:514'
$env:DRIVELINK_GUI_BENCH_VALUE = '0.1'
$env:DRIVELINK_GUI_BENCH_RESPONSE = '32:0:257'
$env:DRIVELINK_GUI_BENCH_MIN_RESPONSE = 'R'
& '<path to gui_monitor_tests.exe>' benchCommand
```

Follow the [first-run procedure](README.md#powered-motors). Send `duty_sp` through the GUI value group and read it back over a Monitor subscription. Exercise the ramp to zero on release, Latch past the watchdog, Hold all and DISARM. In the GUI, manually drag and release, use Latch and press Esc while dragging.

## Pass

Readback equals the sent value and velocity magnitude reaches at least R while commanded. The input is zero after release and after Hold all. The device stays armed after 0.5 s latched and is disarmed at the end. In manual checks, release ramps to rest and Esc stops the motor immediately.
