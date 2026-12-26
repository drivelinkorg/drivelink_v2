---
title: Robot bring-up from the published packages
boards: esp32s3
needs: pi, robot, motor, bno055
---

The last of the [robot checks](README.md#robot-with-ros): both checks on stands pass
first. Needs a release with the arm64 Lyrical packages, a calibrated IMU, a GUI
client, a clear floor and the stands.

## Run

Use a release with the arm64 Lyrical packages and follow the [ROS apt setup](https://drivelinkorg.github.io/drivelink_v2/ros/install/). Install `ros-lyrical-ros-base ros-lyrical-drivelink-bringup` with apt. Source `/opt/ros/lyrical/setup.bash` in a fresh terminal. Verify that all four DriveLink ROS packages are at the release's arm64 version and that `ros2 pkg prefix drivelink_bringup` prints `/opt/ros/lyrical`.

`python3 host/test/ros_bringup_check.py --device <alias> --token-file /etc/drivelink/token --left-label <left label> --right-label <right label> --imu-label <imu label> --controllers-file <robot YAML> --report ros-bringup-check.json` from an interactive terminal. The ROS user must be in the `drivelink` group

Confirm wheels off the floor, current-limited supply, duty cap and power switch. Check forward polarity, then floor travel, IMU yaw, a deliberate DISARM that raises component ERROR, explicit recovery and a GUI Take

## Pass

Exit 0. Positive wheel travel, floor odometry within 20% or 3 cm of measured travel, positive IMU yaw after a positive turn, recovery restores drive with a fresh command, and status confirms disarmed after shutdown

A source-built run (source the workspace, same command) is evidence for the
physical bring-up only: the check stays open until the apt-installed launch passes.
