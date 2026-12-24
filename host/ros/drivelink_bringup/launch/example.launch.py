import math
import tempfile
from pathlib import Path

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument, OpaqueFunction, RegisterEventHandler
from launch.event_handlers import OnProcessExit
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node
from launch_ros.parameter_descriptions import ParameterValue
import xacro
import yaml


IMU_BROADCASTER = 'imu_sensor_broadcaster'
# sensor_msgs/Imu's "orientation unknown" (REP-145): imu_sensor_broadcaster
# takes its covariance only from this static param (imu_i2c/D-31).
UNKNOWN_ORIENTATION_COVARIANCE = [-1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0]
# An IMU without a magnetometer (imu_i2c/D-51): roll and pitch within about
# 5 degrees (0.087 rad squared), and a yaw variance in rad^2 so large that a
# filter ignores the drifting heading.
RELATIVE_YAW_ORIENTATION_COVARIANCE = [0.0076, 0.0, 0.0, 0.0, 0.0076, 0.0, 0.0, 0.0, 1.0e6]


def flag(name, value):
    """A launch argument's true or false."""
    lowered = value.strip().lower()
    if lowered in ('true', '1'):
        return True
    if lowered in ('false', '0'):
        return False
    raise ValueError(f'{name} must be true or false, not {value!r}')


def orientation_covariance(has_orientation, yaw_relative):
    """The IMU broadcaster's orientation covariance for the two launch
    arguments, or None to keep the controllers file's."""
    if yaw_relative and not has_orientation:
        raise ValueError('imu_yaw_relative:=true needs an orientation: leave out imu_orientation:=false')
    if yaw_relative:
        return RELATIVE_YAW_ORIENTATION_COVARIANCE
    return None if has_orientation else UNKNOWN_ORIENTATION_COVARIANCE


def broadcaster_params(config, covariance):
    """The controllers file for the broadcasters' spawner: `config`, or a copy
    whose IMU broadcaster has this orientation covariance."""
    if covariance is None:
        return config
    with open(config, encoding='utf-8') as stream:
        params = yaml.safe_load(stream)
    imu = params.setdefault(IMU_BROADCASTER, {}).setdefault('ros__parameters', {})
    imu['static_covariance_orientation'] = covariance
    with tempfile.NamedTemporaryFile('w', suffix='.yaml', prefix='drivelink_controllers_', delete=False,
                                     encoding='utf-8') as out:
        yaml.safe_dump(params, out)
        return out.name


def launch_robot(context, share):
    def arg(name):
        return LaunchConfiguration(name).perform(context)

    connection = {name: arg(name) for name in ('agent', 'device', 'token_file', 'token')}
    mapping = dict(connection, **{name: arg(name) for name in
                                ('left_label', 'right_label', 'imu_label')})
    # ros2 launch requires a value after :=, so accept Xacro's quoted empty string.
    if mapping['imu_label'] == "''":
        mapping['imu_label'] = ''
    has_imu = bool(mapping['imu_label'])
    has_orientation = flag('imu_orientation', arg('imu_orientation'))
    covariance = orientation_covariance(has_orientation, flag('imu_yaw_relative', arg('imu_yaw_relative')))
    mapping['imu_orientation'] = 'true' if has_orientation else 'false'
    config = arg('controllers_file')
    with open(config, encoding='utf-8') as stream:
        params = yaml.safe_load(stream)['diff_drive_controller']['ros__parameters']
    separation = float(params['wheel_separation'])
    if not math.isfinite(separation) or separation <= 0:
        raise ValueError('diff_drive_controller wheel_separation must be positive and finite')
    mapping['wheel_separation'] = str(separation)
    description = xacro.process_file(str(share / 'urdf' / 'example.urdf.xacro'), mappings=mapping).toxml()
    controllers = [name.strip() for name in arg('recovery_controllers').split(',') if name.strip()]
    if not has_imu:
        controllers = [name for name in controllers if name != IMU_BROADCASTER]
    if not controllers:
        raise ValueError('recovery_controllers must name at least one controller')
    robot = Node(package='robot_state_publisher', executable='robot_state_publisher',
                 parameters=[{'robot_description': ParameterValue(description, value_type=str)}], output='screen')
    manager = Node(package='controller_manager', executable='ros2_control_node',
                   parameters=[config], output='screen')
    diagnostics_params = {name: ParameterValue(value, value_type=str) for name, value in connection.items()}
    diagnostics = Node(package='drivelink_bringup', executable='diagnostics', output='screen',
                       parameters=[dict(diagnostics_params, hardware='drivelink', recovery_controllers=controllers)])
    state_args = ['joint_state_broadcaster']
    if has_imu:
        state_args += [IMU_BROADCASTER, '--controller-ros-args', f'--ros-args -r /{IMU_BROADCASTER}/imu:=/imu']
    state = Node(package='controller_manager', executable='spawner', output='screen',
                 arguments=[*state_args, '--param-file', broadcaster_params(config, covariance),
                            '--controller-manager-timeout', '30'])
    drive = Node(package='controller_manager', executable='spawner', output='screen',
                 arguments=['diff_drive_controller', '--inactive', '--controller-manager-timeout', '30',
                            '--param-file', config,
                            '--controller-ros-args', '--ros-args -r /diff_drive_controller/cmd_vel:=/cmd_vel '
                            '-r /diff_drive_controller/odom:=/odom'])
    # Keep the spawners from racing for the controller_manager's switch service.
    after_state = RegisterEventHandler(OnProcessExit(
        target_action=state, on_exit=lambda event, _: [drive] if event.returncode == 0 else []))
    return [after_state, robot, manager, diagnostics, state]


def generate_launch_description():
    share = Path(get_package_share_directory('drivelink_bringup'))
    defaults = {
        'agent': 'tcp://127.0.0.1:47620', 'device': 'dev', 'token_file': '/etc/drivelink/token', 'token': '',
        'left_label': 'left', 'right_label': 'right', 'imu_label': 'imu', 'imu_orientation': 'true',
        'imu_yaw_relative': 'false',
        'controllers_file': str(share / 'config' / 'controllers.yaml'),
        'recovery_controllers': f'joint_state_broadcaster,{IMU_BROADCASTER},diff_drive_controller',
    }
    return LaunchDescription([
        *(DeclareLaunchArgument(name, default_value=value) for name, value in defaults.items()),
        OpaqueFunction(function=launch_robot, args=[share]),
    ])
