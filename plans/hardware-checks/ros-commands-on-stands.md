---
title: ROS commands and lease on stands
boards: esp32s3
needs: pi, robot, motor
---

## Run

On the Pi 5 with the packaged agent and the real ESP with the robot on stands and the wheels off the ground. Follow the [first-run procedure](README.md#powered-motors) and use a controller `duty_limit` of at most 0.2 or `--set-duty-limit`. Source ROS and the workspace, then run `python3 host/test/ros_command_check.py --device <alias> --token-file /etc/drivelink/token --joint left_wheel=<left label> --joint right_wheel=<right label> --confirm-first-run --report ros-command-check.json` as a ROS user in the `drivelink` group. When DDS on a single machine delivers nothing, use `FASTDDS_BUILTIN_TRANSPORTS=SHM`. Dry run passed on Lyrical in WSL (2026-11-21): `--mock` against vdev behind the agent, all 33 results PASS

The command path through `ros2_control_node` and `forward_command_controller` per wheel: velocity, position and duty (mode written, ARM on claim, DISARM on release), polarity, a NaN hold, a velocity → position switch while armed (5b), a GUI Take ending the component, the device disarmed on every exit

## Pass

Exit 0 with positive velocity within 30% of +2 rad/s, then back under 0.2 rad/s. A +1 rad step reaches within 0.15 rad in 3 s, and duty +0.15 produces positive velocity. The device stays armed and still with no command. After the Take, the component leaves active state within 1 s and the device disarms. Cleanup reads disarmed.
