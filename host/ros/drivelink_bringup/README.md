# drivelink_bringup

Example two-wheel differential drive with an optional IMU, on the
[drivelink_hardware](../drivelink_hardware/README.md) plugin. The user guide has
the [installation](https://drivelinkorg.github.io/drivelink_v2/ros/install/),
the [example launch](https://drivelinkorg.github.io/drivelink_v2/ros/example/),
the [launch reference](https://drivelinkorg.github.io/drivelink_v2/reference/ros/)
and [recovery](https://drivelinkorg.github.io/drivelink_v2/ros/recover/).

## IMU options

- **No IMU.** Pass `imu_label=""` to `drivelink_diff_drive` in Xacro to omit the
  sensor. With `ros2 launch drivelink_bringup example.launch.py`, pass
  `imu_label:="''"`.
- **Relative yaw** (an MPU6050, which has no magnetometer). Pass
  `imu_yaw_relative:=true`: the launch sets the IMU broadcaster's
  `static_covariance_orientation` to 0.0076 rad² (5°) for roll and pitch and
  10⁶ for yaw, so a localization filter ignores the drifting heading
  (imu_i2c/D-51). The quaternion itself is unchanged. Measure and set the gyro
  bias first ([imu.i2c](../../../docs/protocol/imu.md#model-mpu6050)): each °/s
  tilts roll or pitch by 2°. The argument also suits a BNO055 in IMU mode, whose
  yaw has no magnetometer either.
- **IMU without orientation** (a BNO055 mode without fusion). Pass `imu_orientation:=false` (Xacro: `imu_orientation="false"`). The
  sensor then gets `orientation=unknown` and exports the identity quaternion,
  and the launch sets the IMU broadcaster's `static_covariance_orientation` to
  `[-1, 0, …]`, which `sensor_msgs/Imu` reads as orientation unknown. The launch refuses it
  together with `imu_yaw_relative:=true`.
- **Default `true`.** The plugin refuses an IMU whose samples carry no
  quaternion ([orientation](../drivelink_hardware/README.md#joints-and-sensors),
  imu_i2c/D-31). `config/controllers.yaml` keeps this default.

## Source map

| Concern | Contract | Source |
|---|---|---|
| Geometry | The launch reads `diff_drive_controller.ros__parameters.wheel_separation` from the selected controller YAML, checks that it is positive and finite, and passes it to Xacro for the wheel joint origins | [Controller defaults](config/controllers.yaml), [launch](launch/example.launch.py), [robot Xacro](urdf/example.urdf.xacro) |
| Instance mapping | Xacro maps both wheel labels and adds an IMU sensor when `imu_label` is set | [Hardware Xacro](urdf/drivelink.ros2_control.xacro), [plugin mapping](../drivelink_hardware/README.md#urdf-mapping) |
| Startup | The joint-state broadcaster starts first, with the IMU broadcaster if enabled. Their spawner must succeed before the drive controller loads inactive | [Launch](launch/example.launch.py) |
| Recovery | Diagnostics observes through a separate connection. Recovery acknowledges the fault and restores hardware and the configured controllers. The launch removes the IMU broadcaster from `recovery_controllers` when the IMU is disabled. The controller-manager service deadline defaults to 30 s via `service_timeout_s` | [Diagnostics node](src/diagnostics.cpp), [recovery logic](src/recovery.hpp) |

## Build from source

Install the
[ROS build prerequisites](../../../docs/development.md#validation-toolsvalidatepy),
then run the following from the colcon workspace root.

```sh
source /opt/ros/${ROS_DISTRO}/setup.bash
colcon build --packages-up-to drivelink_bringup
source install/setup.bash
```

## Tests

| Coverage | Entry point |
|---|---|
| Recovery logic ([tests](test/test_recovery.cpp)) and the installed launch with and without an IMU, and with each orientation covariance, against vdev behind the agent | Run `python tools/validate.py --only ros` from the repository root. Use `ros-jazzy` for the same check in the Jazzy container |
| Apt-installed launch | Select `ros-deb-install` and its required package inputs. The check uses signed test packages in clean containers ([validation matrix](../../../docs/development.md#validation-toolsvalidatepy)) |
| Physical bringup | Run the [robot bring-up procedure](../../../plans/hardware-checklist.md#robot-bring-up-from-the-published-packages-h4c--h4d) from an interactive terminal with the specified equipment and operator confirmation. The [bringup check](../../test/ros_bringup_check.py) supports a vdev dry run with `--mock` |
