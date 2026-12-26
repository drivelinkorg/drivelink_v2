---
title: ROS state of the robot on stands
boards: esp32s3
needs: pi, robot, bno055
---

The first of the [robot checks](README.md#robot-with-ros). The IMU is calibrated.

## Run

On the Pi 5 with the packaged agent and the real ESP (robot on stands with wheels free) for a read-only check. Build the [ROS workspace](../../host/ros/drivelink_bringup/README.md) with `colcon build --packages-up-to drivelink_hardware` and source it, then `python3 host/test/ros_state_check.py --device <alias> --token-file /etc/drivelink/token --joint left_wheel=<left label> --joint right_wheel=<right label> --imu imu=<imu label> --state-rate 100 --report ros-state-check.json` (the ROS user in the `drivelink` group).

Run `ros2_control_node` with the plugin, `joint_state_broadcaster` and `imu_sensor_broadcaster`. Check `/joint_states` and IMU data at the state rate, with the IMU at rest, after turning each wheel one revolution forward by hand, and when tilting the robot nose up.

## Pass

Exit 0 with finite values, streams at least 80% of the state rate and quaternion magnitude within 0.02 of 1. At rest, acceleration magnitude is 9.81 ± 0.5 m/s² and angular rate magnitude is below 0.05 rad/s. Each wheel reports +2π ± 15% and below 0.05 rad/s when still. A negative turn reading indicates inverted polarity. Pitch changes 20–40° with the REP 103 sign and the component remains active.
