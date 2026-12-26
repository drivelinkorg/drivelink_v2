---
title: GUI calibration panel on a BNO055
boards: esp32s3
needs: bno055
---

Run [bno055-calibration](bno055-calibration.md) first and keep the sensor powered.

## Run

In PowerShell, substitute the binary path and hardware-specific values. Use normal firmware and the real `imu.i2c` (model `bno055`) on the sensor loop in NDOF with no unsaved changes. Substitute its ref if different from `48:0`.

```powershell
$env:DRIVELINK_GUI_BENCH_ENDPOINT = 'serial://COMn'
$env:DRIVELINK_GUI_BENCH_IMU = '48:0'
$env:DRIVELINK_GUI_BENCH_CAL_WAIT = '300'
& '<path to gui_panel_tests.exe>' benchCalibration
```

Calibrate as needed while the script prints levels every 5 s. In the panel, Read at 3/3/3/3, Export and Import that file, and Apply (write, then apply). Check the new sample and staged `calibration.*` parameters, then REVERT. During calibration motions, manually check the levels, orientation preview against the physical axes and heading convention. Also try a file from another device, Cancel when applying, and Esc during Apply.

## Pass

Read, Export and Apply succeed at 3/3/3/3. Re-importing the exported file shows no warnings. The panel reports "Applied" with fresh samples, staged parameters match the file, levels stay at 3 and cleanup leaves no unsaved changes. In manual checks, preview axes turn with the sensor, yaw increases clockwise, the other-device warning appears and Cancel sends nothing.
