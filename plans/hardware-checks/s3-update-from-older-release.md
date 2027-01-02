---
title: A real ESP32-S3 with v0.3.2 updates to the current firmware
boards: esp32s3
needs: bno055
phase: distribution:DU12
---

DU5 showed the update in QEMU, where there is no BNO055, no USB-UART and no real flash time. Host code only, so the check was
deferred (distribution/D-25).

## Run

1. Flash the parts of the released `drivelink-firmware-0.3.2.zip` with a full erase, at the addresses in its `flash_args.json`. It brings its
   own partition table for 16 MB.
2. With the CLI of v0.3.2, add an `imu.bno055` with its pins and a servo output, save a device name, and restart. Both run. Nothing is
   connected to the servo pin.
3. With the current CLI, without `--baud`: `info`, `arm`, `disarm`, then `ota-upload` of the current generic image.
4. `ota-status`, then `reboot`.
5. `ota-upload` again, then `ota-confirm`. Add a `bus.i2c` with the old pins, wire the IMU to it, set the servo's unit, save and restart.
6. Put the normal image and the 4 MB partition table back with `python tools/bench_fw.py normal`.

## Pass

- `info` says core v12 and `update_only`, `arm` is refused, and `disarm` works.
- The upload warns about both. It ends with exit code 6, names an invalid layout and a module that fails, and the image stays unconfirmed.
- After the `reboot`, v0.3.2 runs again with the name and a running IMU.
- After the confirm, the name and the IMU's calibration are still there, and the IMU and the servo run once they have
  their bus and unit.
