---
title: Powered closed loop on an aux
boards: esp32s3, h723, s3-aux, f411
needs: motor
phase: aux_controller:12
---

## Run

Follow the [first-run procedure](README.md#powered-motors), with a hardware
cutoff, a secured unloaded motor and a main loop stack of at least 4,096 bytes.
Check the encoder polarity at low duty first. During every powered run read the
main's stack marks (`cli task-stats`) and the aux's control timing on its console.
Run it with the S3 aux on SPI and I2C, then with the F411. Settings:
[Equipment-dependent aux checks](../../docs/bench.md#equipment-dependent-aux-checks).

## Pass

- **Steps and mode changes:** both transports' velocity and position responses,
  compared with the local cascade on the same motor and limits. Duty stays
  bounded, and each mode switch needs a fresh command.
- **Live gains, watchdog and link loss:** a new run uses the acknowledged gains.
  PWM and driver enable go low after the watchdog and after link loss while
  moving, and stay off until an explicit re-arm and a fresh command.
- **Tune and ROS:** the controller is found by descriptor names, a Tune run and
  commanded ROS tracking are recorded, and teardown leaves the device disarmed.
