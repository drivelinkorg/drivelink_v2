#!/usr/bin/env python3
"""H4a deferred hardware check: DriveLink state through the real ros2_control stack.

Runs the drivelink_hardware plugin (drivelink_hardware/DriveLinkSystem) inside
`ros2_control_node`, with joint_state_broadcaster and imu_sensor_broadcaster,
against a real ESP behind drivelink-agent on the Pi, and checks what ROS sees.
State interfaces only: nothing is commanded, armed or written. The plugin takes
the agent's lease while active (that is the only thing it changes).

Checks, in order (each printed as PASS/FAIL with the numbers):
  1 streaming  /joint_states >= 80 % of --state-rate over 3 s, every joint
               present, finite; IMU messages >= 80 %, finite, |q| within 0.02 of 1
  2 IMU rest   |linear_acceleration| within 0.5 of 9.81 m/s^2 and
               |angular_velocity| < 0.05 rad/s over 2 s (robot kept still)
  3 wheels     (real) per joint: one full revolution FORWARD by hand moves the
               position by +2*pi within 15 %; held still, |velocity| < 0.05 rad/s
  4 IMU tilt   (real) nose up by about 30 deg: pitch changes by 20..40 deg with
               the sign REP 103 expects (nose up is negative pitch about +Y)
  5 active     the controller_manager reports the "drivelink" hardware
               component active, i.e. the plugin configured, took the lease
               and subscribed its groups

Run it in a shell where ROS 2 and the workspace install space are sourced
(`source /opt/ros/$ROS_DISTRO/setup.bash; source INSTALL/setup.bash`); it needs
`ros2` and the package drivelink_hardware (`ros2 pkg prefix drivelink_hardware`).
It starts its own ros2_control_node and spawners, so stop anything else that
already drives the device (the plugin refuses a lease held by another client).

Real hardware (the robot on stands, wheels free, ESP behind the agent):

  python3 host/test/ros_state_check.py --agent tcp://127.0.0.1:47620 \\
      --device base --token-file /etc/drivelink/token \\
      --joint left_wheel=left --joint right_wheel=right --imu imu=imu \\
      --state-rate 100 --report ros-state-check.json

First run: nothing is commanded (state only), but the robot must still be on
stands: you will be turning wheels by hand next to it and tilting it. Joint
labels (--joint NAME=LABEL, e.g. left_wheel=left) and the IMU label are the
instance labels of the device layout; each joint exports position and
velocity, the IMU its orientation, angular velocity and linear acceleration.

Pass means exit 0 and a PASS (or SKIPPED) line for every check. A negative
revolution means the encoder polarity is inverted (fix the layout or the
URDF, not this script).

--mock needs no hardware: it starts drivelink-vdev behind drivelink-agent
with the example layout (controllers "left" and "right" on mock actuators and
feedback; imu.i2c "imu", vdev's simulated BNO055 on bus.i2c, imu_i2c I4),
checks that the IMU turns at vdev's 0.1 rad/s, stops the motion through vdev's
scenario file, runs checks 1, 2 and 5 and skips 3 and 4:

  python3 host/test/ros_state_check.py --mock --vdev V --agent-bin A --cli C
"""
import argparse
import math
import sys
import time

import ros_checks
from ros_checks import (HW_NAME, Fail, component_active, manager_yaml, mean, report, require_device, run_spawner,
                        start_control_node, start_mock_wheels, xml_escape)

IMU_TOPIC = '/imu_sensor_broadcaster/imu'
IMU_INTERFACES = ['orientation.x', 'orientation.y', 'orientation.z', 'orientation.w',
                  'angular_velocity.x', 'angular_velocity.y', 'angular_velocity.z',
                  'linear_acceleration.x', 'linear_acceleration.y', 'linear_acceleration.z']
GRAVITY = 9.81
SIM_RATE = 0.1  # vdev's simulated yaw rate, rad/s (imu_i2c/D-40)


def finite(x):
    return isinstance(x, float) and math.isfinite(x)


# ------------------------------------------------------------- ROS side

def make_urdf(args, token):
    sensors = []
    if args.imu:
        name, label = args.imu
        sensors = [f'    <sensor name="{name}">', f'      <param name="instance">{xml_escape(label)}</param>',
                   *(f'      <state_interface name="{i}"/>' for i in IMU_INTERFACES), '    </sensor>']
    return ros_checks.make_urdf(args, token, 'drivelink_state_check', sensors=sensors)


def make_yaml(args):
    out = manager_yaml(args)
    if args.imu:
        out += ['    imu_sensor_broadcaster:', '      type: imu_sensor_broadcaster/IMUSensorBroadcaster']
        out += ['imu_sensor_broadcaster:', '  ros__parameters:', f'    sensor_name: {args.imu[0]}',
                f'    frame_id: {args.imu[0]}_link']
    return '\n'.join(out) + '\n'


class Probe(ros_checks.Probe):
    """The shared probe that also collects the IMU topic."""

    def __init__(self, urdf, want_imu):
        self.imus = []   # (monotonic receive time, message data)
        super().__init__('drivelink_state_check', urdf)
        if want_imu:
            from sensor_msgs.msg import Imu
            self.node.create_subscription(Imu, IMU_TOPIC, self._imu, 50)

    def _imu(self, m):
        with self.lock:
            self.imus.append((time.monotonic(), {
                'q': [m.orientation.x, m.orientation.y, m.orientation.z, m.orientation.w],
                'w': [m.angular_velocity.x, m.angular_velocity.y, m.angular_velocity.z],
                'a': [m.linear_acceleration.x, m.linear_acceleration.y, m.linear_acceleration.z]}))

    def window(self, seconds):
        """Messages received during the next `seconds`."""
        with self.lock:
            j0, i0 = len(self.joints), len(self.imus)
        t0 = time.monotonic()
        time.sleep(seconds)
        t1 = time.monotonic()
        with self.lock:
            return [m for _, m in self.joints[j0:]], [m for _, m in self.imus[i0:]], t1 - t0


def pitch_deg(q):
    """Pitch about +Y of a ZYX (yaw-pitch-roll) quaternion [x, y, z, w], degrees."""
    x, y, z, w = q
    s = max(-1.0, min(1.0, 2 * (w * y - z * x)))
    return math.degrees(math.asin(s))


# ------------------------------------------------------------------- checks

def check_streaming(args, probe):
    joints, imus, dt = probe.window(3.0)
    want = args.state_rate * 0.8
    rate = len(joints) / dt
    names = {n for m in joints for n in m['name']}
    missing = [n for n, _ in args.joint if n not in names]
    bad = sum(1 for m in joints for v in m['position'] + m['velocity'] if not finite(v))
    ok = report('1 streaming /joint_states', 'PASS' if rate >= want and not missing and not bad else 'FAIL',
                f'{rate:.1f} Hz (need >= {want:.1f}), {len(joints)} msgs in {dt:.1f} s, missing joints {missing}, '
                f'non-finite values {bad}', rate_hz=rate, messages=len(joints), missing=missing, non_finite=bad)
    if args.imu:
        irate = len(imus) / dt
        bad = sum(1 for m in imus for v in m['q'] + m['w'] + m['a'] if not finite(v))
        norms = [math.sqrt(sum(c * c for c in m['q'])) for m in imus]
        worst = max((abs(n - 1) for n in norms), default=float('nan'))
        good = irate >= want and not bad and worst <= 0.02
        ok &= report('1 streaming IMU', 'PASS' if good else 'FAIL',
                     f'{irate:.1f} Hz (need >= {want:.1f}), {len(imus)} msgs, non-finite values {bad}, '
                     f'worst | |q|-1 | {worst:.4f} (need <= 0.02)', rate_hz=irate, messages=len(imus),
                     non_finite=bad, quaternion_norm_error=worst)
    return ok


def check_imu_rest(args, probe):
    if not args.mock:
        input('Keep the robot still on its stands, then press Enter... ')
    _, imus, dt = probe.window(2.0)
    if not imus:
        return report('2 IMU at rest', 'FAIL', 'no IMU messages')
    amag = mean([math.sqrt(sum(c * c for c in m['a'])) for m in imus])
    wmax = max(math.sqrt(sum(c * c for c in m['w'])) for m in imus)
    accel_ok = abs(amag - GRAVITY) <= 0.5
    gyro_ok = wmax < 0.05
    text = (f'|a| {amag:.3f} m/s^2 (need {GRAVITY} +- 0.5), max |w| {wmax:.4f} rad/s (need < 0.05), '
            f'{len(imus)} msgs')
    vals = {'accel_magnitude': amag, 'gyro_max': wmax, 'messages': len(imus)}
    return report('2 IMU at rest', 'PASS' if accel_ok and gyro_ok else 'FAIL', text, **vals)


def check_imu_turning(probe):
    """(mock) vdev's simulated IMU turns at its default rate about +z."""
    _, imus, _ = probe.window(1.0)
    if not imus:
        return report('IMU turning (mock)', 'FAIL', 'no IMU messages')
    wz = mean([m['w'][2] for m in imus])
    ok = abs(wz - SIM_RATE) <= 0.1 * SIM_RATE
    return report('IMU turning (mock)', 'PASS' if ok else 'FAIL',
                  f'mean angular_velocity.z {wz:.4f} rad/s (need {SIM_RATE} +- 10 %), {len(imus)} msgs',
                  angular_velocity_z=wz, messages=len(imus))


def stop_mock_motion(probe, scenario):
    """(mock) Stops vdev's simulated motion, then waits until ROS sees it."""
    stage = scenario.with_suffix('.tmp')
    stage.write_text('1 imu-motion 0\n', encoding='ascii')
    stage.replace(scenario)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        _, imus, _ = probe.window(0.3)
        if imus and max(abs(m['w'][2]) for m in imus) < 0.01:
            return
    raise Fail('the simulated IMU did not come to rest after imu-motion 0')


def check_wheels(args, probe):
    ok = True
    for name, _ in args.joint:
        idx = None
        base = probe.latest_joint()
        if base is None or name not in base['name']:
            ok &= report(f'3 wheel {name}', 'FAIL', 'no /joint_states sample for it')
            continue
        idx = base['name'].index(name)
        input(f'Turn {name} one full revolution FORWARD (the robot\'s driving direction) by hand, '
              f'then press Enter... ')
        end = probe.latest_joint()
        moved = end['position'][idx] - base['position'][idx]
        revs = moved / (2 * math.pi)
        within = abs(moved - 2 * math.pi) <= 0.15 * 2 * math.pi
        text = f'moved {moved:+.3f} rad = {revs:+.3f} revolutions (need +2*pi = +6.283 rad +- 15 %)'
        if moved < 0 and abs(abs(moved) - 2 * math.pi) <= 0.15 * 2 * math.pi:
            text += '; NEGATIVE: the polarity is inverted (forward motion reads as backward)'
        ok &= report(f'3 wheel {name} revolution', 'PASS' if within else 'FAIL', text, position_change_rad=moved,
                     revolutions=revs)
        input(f'Hold {name} still, then press Enter... ')
        joints, _, _ = probe.window(1.0)
        vmax = max((abs(m['velocity'][m['name'].index(name)]) for m in joints if name in m['name']),
                   default=float('nan'))
        ok &= report(f'3 wheel {name} still', 'PASS' if vmax < 0.05 else 'FAIL',
                     f'max |velocity| {vmax:.4f} rad/s (need < 0.05) over {len(joints)} msgs', velocity_max=vmax)
    return ok


def check_tilt(args, probe):
    def pitch():
        _, imus, _ = probe.window(0.5)
        return mean([pitch_deg(m['q']) for m in imus if all(finite(c) for c in m['q'])])
    input('Keep the robot level and still, then press Enter (reads the starting pitch)... ')
    before = pitch()
    input('Tilt the robot nose up by about 30 degrees and hold it, then press Enter... ')
    after = pitch()
    delta = after - before
    sign = 'negative' if delta < 0 else 'positive'
    magnitude_ok = 20 <= abs(delta) <= 40
    sign_ok = delta < 0
    text = (f'pitch {before:+.1f} -> {after:+.1f} deg, change {delta:+.1f} deg (need 20..40 in magnitude); '
            f'sign {sign}, expected negative (REP 103: nose up is negative pitch about +Y, x forward, z up)')
    if magnitude_ok and not sign_ok:
        text += '; the IMU axes or mounting do not follow REP 103'
    return report('4 IMU tilt', 'PASS' if magnitude_ok and sign_ok else 'FAIL', text, pitch_before_deg=before,
                  pitch_after_deg=after, change_deg=delta, sign=sign)


def check_lease(args, probe):
    try:
        components = probe.hardware_components()
    except Fail as e:
        return report('5 component active', 'FAIL', str(e))
    found = [c for c in components if c.name == HW_NAME]
    if not found:
        return report('5 component active', 'FAIL', f'no hardware component "{HW_NAME}" (have {[c.name for c in components]})')
    c = found[0]
    state = c.state.label
    states = [i.name for i in c.state_interfaces]
    want = 2 * len(args.joint) + (len(IMU_INTERFACES) if args.imu else 0)
    ok = state == 'active' and len(states) == want
    return report('5 component active', 'PASS' if ok else 'FAIL',
                  f'component "{c.name}" ({c.plugin_name}) is {state} (need active), {len(states)} state interfaces '
                  f'(need {want}); active means the agent lease is held and the groups stream',
                  state=state, plugin=c.plugin_name, state_interfaces=states)


# --------------------------------------------------------------------- main

def wait_active(probe, node, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if component_active(probe):
            return
        if not node.alive():
            break
        time.sleep(0.5)
    what = 'ros2_control_node exited' if not node.alive() else f'did not become active within {timeout} s'
    raise Fail(f'the hardware component "{HW_NAME}": {what}; '
               f'ros2_control_node output:\n{node.tail(40)}')


def run(args, tmp):
    token = None
    if args.mock:
        token = start_mock_wheels(args, tmp)
        args.imu = ('imu', 'imu')
    elif args.token:
        token = args.token
    require_device(args)
    if not 0 < args.state_rate <= 10000:
        raise Fail('--state-rate must be in (0, 10000]')

    urdf, yaml = tmp / 'drivelink.urdf', tmp / 'controllers.yaml'
    urdf.write_text(make_urdf(args, token))
    yaml.write_text(make_yaml(args))
    probe = Probe(urdf.read_text(), bool(args.imu))
    try:
        node = start_control_node(yaml)
        wait_active(probe, node)
        run_spawner(['joint_state_broadcaster'], yaml, node)
        if args.imu:
            run_spawner(['imu_sensor_broadcaster'], yaml, node)
        time.sleep(0.5)
        ok = check_streaming(args, probe)
        if args.mock:
            ok &= check_imu_turning(probe)
            stop_mock_motion(probe, tmp / 'scenario')
        if args.imu:
            ok &= check_imu_rest(args, probe)
        else:
            report('2 IMU at rest', 'SKIPPED', 'no --imu given')
        if args.mock:
            report('3 wheel revolution', 'SKIPPED', '(mock) needs hands on real wheels')
            report('4 IMU tilt', 'SKIPPED', '(mock) needs a real tilt')
        else:
            ok &= check_wheels(args, probe)
            if args.imu:
                ok &= check_tilt(args, probe)
            else:
                report('4 IMU tilt', 'SKIPPED', 'no --imu given')
        ok &= check_lease(args, probe)
        if not node.alive():
            ok &= report('ros2_control_node', 'FAIL', 'exited during the checks:\n' + node.tail(30))
        return ok
    finally:
        probe.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ros_checks.add_arguments(ap)
    ap.add_argument('--imu', type=ros_checks.parse_pair, metavar='NAME=LABEL')
    ap.add_argument('--ws', help='workspace install space; informational: source it before running')
    args = ap.parse_args()
    return ros_checks.run_check('ros state check', args, lambda tmp: run(args, tmp), lambda: {
        'state_rate_hz': args.state_rate, 'joints': args.joint, 'imu': args.imu})


if __name__ == '__main__':
    sys.exit(main())
