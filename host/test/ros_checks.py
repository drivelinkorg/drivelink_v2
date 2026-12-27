"""What the ROS checks share: child processes, results, the mock layout, the CLI as an observer, the
rclpy probe, the URDF and controller file of a wheel, and the frame of a check's main().

ros_state_check.py, ros_command_check.py and ros_bringup_check.py import this module; it runs nothing itself.
"""
import argparse
import json
import os
from pathlib import Path
import queue
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

PLUGIN = 'drivelink_hardware/DriveLinkSystem'
HW_NAME = 'drivelink'
CLI_CLIENT = 'gui-take-sim'
I2C_BUS, IMU_I2C = 0x41, 48  # bus.i2c, imu.i2c
PROCS = []
RESULTS = []

# controller.cascade_pid (type 0x20) item ids and the mock layout's tuning.
PID_TYPE = 32
ITEM_DUTY_LIMIT, ITEM_VEL_KP, ITEM_VEL_KI, ITEM_POS_KP, ITEM_POS_KI = 17, 32, 33, 48, 49
# Chosen against actuator.mock (gain 10 rad/s per unit duty, tau 0.1 s, deadband
# 0.02): velocity PI kp 0.12, ki 0.8 (closed loop poles about -6 and -12, 2 rad/s
# settles within 0.5 s, the 0.2 steady duty is ten times the deadband); the
# position loop is P 3 (a 1 rad step starts at 3 rad/s, time constant about
# 0.3 s) with a small I 0.5 that pushes through the deadband. These are the
# gains host/test/motor_smoke.py's mock run tracks with.
MOCK_GAINS = {ITEM_VEL_KP: 0.12, ITEM_VEL_KI: 0.8, ITEM_POS_KP: 3.0, ITEM_POS_KI: 0.5}


class Fail(Exception):
    pass


# -------------------------------------------------------------------- processes

class Proc:
    """A child in its own process group, with stdout/stderr kept for diagnostics."""

    def __init__(self, name, argv, env=None):
        self.name, self.argv = name, argv
        self.lines, self._q = [], queue.Queue()
        self.p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
                                  env=env, start_new_session=True)
        self._thread = threading.Thread(target=self._pump, daemon=True)
        self._thread.start()
        PROCS.append(self)

    def _pump(self):
        for line in self.p.stdout:
            line = line.rstrip('\n')
            self.lines.append(line)
            self._q.put(line)

    def next_line(self, timeout, prefix=''):
        deadline = time.monotonic() + timeout
        while True:
            try:
                line = self._q.get(timeout=0.2)
                if line.startswith(prefix):
                    return line
            except queue.Empty:
                pass
            if self.p.poll() is not None and self._q.empty():
                raise Fail(f'{self.name} exited ({self.p.returncode}) before printing {prefix!r}:\n' + self.tail())
            if time.monotonic() >= deadline:
                raise Fail(f'{self.name}: no {prefix!r} line within {timeout} s:\n' + self.tail())

    def tail(self, n=25):
        return '\n'.join('    ' + l for l in self.lines[-n:])

    def alive(self):
        return self.p.poll() is None

    def _signal(self, sig):
        try:
            os.killpg(self.p.pid, sig)
        except (ProcessLookupError, PermissionError):
            pass

    def stop(self, int_wait=8, term_wait=5):
        """SIGINT, then SIGTERM, then SIGKILL to the whole process group, bounded."""
        for sig, wait in ((signal.SIGINT, int_wait), (signal.SIGTERM, term_wait), (signal.SIGKILL, 5)):
            self._signal(sig)
            deadline = time.monotonic() + wait
            while time.monotonic() < deadline:
                if self.p.poll() is not None:
                    break
                time.sleep(0.05)
            if self.p.poll() is not None:
                break
        # a leader that exited may leave group members behind
        self._signal(signal.SIGKILL)
        try:
            self.p.wait(timeout=5)
        except subprocess.TimeoutExpired:
            pass
        self._thread.join(timeout=2)


def stop_all():
    for proc in reversed(PROCS):
        proc.stop()
    PROCS.clear()


# -------------------------------------------------------------------- reporting

def report(name, verdict, text, **values):
    """verdict: PASS, FAIL or SKIPPED."""
    print(f'{verdict:7} {name}: {text}', flush=True)
    RESULTS.append({'check': name, 'verdict': verdict, 'detail': text, 'values': values})
    return verdict != 'FAIL'


def mean(xs):
    return sum(xs) / len(xs) if xs else float('nan')


# ---------------------------------------------------------------- mock topology

def mock_cli(cli, endpoint, *command, code=0):
    run = subprocess.run([cli, '--endpoint', endpoint, '--json', *map(str, command)],
                         capture_output=True, text=True, timeout=30)
    try:
        envelope = json.loads(run.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        raise Fail(f'cli {command}: no JSON on stdout (exit {run.returncode}): {run.stderr}') from None
    if run.returncode != code or envelope.get('ok') != (code == 0):
        raise Fail(f'cli {command}: exit {run.returncode}: {run.stdout} {run.stderr}')
    return envelope.get('data', envelope)


def mock_reboot(cli, endpoint):
    try:
        mock_cli(cli, endpoint, 'reboot')
    except Fail:
        pass
    deadline = time.monotonic() + 20
    while True:
        time.sleep(0.4)
        try:
            return mock_cli(cli, endpoint, 'info')
        except Fail:
            if time.monotonic() > deadline:
                raise Fail('the vdev did not come back after the reboot') from None


def start_mock(args, tmp, token, *, gains=None, scenario=None, include_imu=True, imu_model='bno055'):
    """vdev with the example layout behind drivelink-agent. Returns (agent url, alias).

    With the IMU, vdev always gets a scenario file (by default `tmp/scenario`)
    for its simulated sensors."""
    if include_imu and scenario is None:
        scenario = tmp / 'scenario'
    for name in ('vdev', 'agent_bin', 'cli'):
        path = getattr(args, name)
        if not path or not os.path.isfile(path):
            raise Fail(f'--mock needs --{name.replace("_", "-")} (or DRIVELINK_{name.split("_")[0].upper()}): {path!r}')
    argv = [args.vdev, '--port', '0', '--state', str(tmp / 'vdev')]
    if scenario is not None:
        argv += ['--scenario-file', str(scenario)]
    vdev = Proc('vdev', argv)
    endpoint = vdev.next_line(15, 'READY ')[len('READY '):]
    info = mock_cli(args.cli, endpoint, 'info')
    control = next(loop for loop in info['loops'] if loop['realtime'])
    sensor = next(loop for loop in info['loops'] if not loop['realtime'])
    # Example layout: per side an actuator.mock (112), a feedback.mock (113) and a
    # controller.cascade_pid (32) on the control loop; optionally on the sensor
    # loop a bus.i2c (0x41) and an imu.i2c (48): vdev's simulated BNO055 at 0x28
    # (the default model and address) or MPU6050 at 0x68, turning at 0.1 rad/s (imu_i2c/D-40).
    act, fb, pid = 112, 113, PID_TYPE
    made = {}
    for side in ('left', 'right'):
        made[side] = {kind: mock_cli(args.cli, endpoint, 'add', t, f'{label}', control['id'])['instance']
                      for kind, t, label in (('act', act, f'{side}_act'), ('fb', fb, f'{side}_enc'))}
        made[side]['pid'] = mock_cli(args.cli, endpoint, 'add', pid, side, control['id'])['instance']
    sets = []
    for m in made.values():
        sets += [f'{fb}:{m["fb"]}:1={(act << 8) | m["act"]}',
                 f'{pid}:{m["pid"]}:1={(act << 8) | m["act"]}', f'{pid}:{m["pid"]}:2={(fb << 8) | m["fb"]}']
        if gains:
            sets += [f'{pid}:{m["pid"]}:{item}={gain}' for item, gain in gains.items()]
    if include_imu:
        bus = mock_cli(args.cli, endpoint, 'add', I2C_BUS, 'imu_bus', sensor['id'])['instance']
        imu = mock_cli(args.cli, endpoint, 'add', IMU_I2C, 'imu', sensor['id'])['instance']
        # bus.i2c unit (1) 0, sda (2) 8 and scl (3) 9; imu.i2c's bus ref (8).
        sets += [f'{I2C_BUS}:{bus}:1=0', f'{I2C_BUS}:{bus}:2=8', f'{I2C_BUS}:{bus}:3=9',
                 f'{IMU_I2C}:{imu}:8={(I2C_BUS << 8) | bus}']
        if imu_model == 'mpu6050':
            sets += [f'{IMU_I2C}:{imu}:102=1', f'{IMU_I2C}:{imu}:3=104']  # model, address 0x68
    mock_cli(args.cli, endpoint, 'set', *sets)
    rate = max(1000, int(args.state_rate))
    mock_cli(args.cli, endpoint, 'set', f'5:{control["id"]}:1={rate}',
             f'5:{sensor["id"]}:1={max(int(sensor["rate_hz"]), int(args.state_rate))}')
    mock_cli(args.cli, endpoint, 'save')
    mock_reboot(args.cli, endpoint)
    instances = mock_cli(args.cli, endpoint, 'instances')
    bad = [i for i in instances if i['type'] != 5 and i['state'] != 0]
    if bad:
        raise Fail(f'mock layout instances not running: {bad}')
    agent = Proc('agent', [args.agent_bin, '--port', '0', '--token', token, '--device', f'dev={endpoint}',
                           '--retry-ms', '300', '--hello-timeout-ms', '500'])
    url = agent.next_line(15, 'READY ')[len('READY '):]
    return url, 'dev'


# ------------------------------------------------------- the CLI as an observer

class Observer:
    """drivelink-cli through the agent: arm state, the mode param, DISARM, the lease."""

    def __init__(self, cli, agent, device, token):
        self.cli, self.agent, self.device = cli, agent, device
        self.env = dict(os.environ, DRIVELINK_AGENT_TOKEN=token)

    def argv(self, *command, device=True, lease=False):
        argv = [self.cli, '--endpoint', self.agent]
        if device:
            argv += ['--device', self.device]
        if lease:
            argv += ['--client-name', CLI_CLIENT, '--lease']
        return argv + ['--json', *map(str, command)]

    def call(self, *command, device=True, code=0, timeout=15):
        try:
            run = subprocess.run(self.argv(*command, device=device), capture_output=True, text=True,
                                 timeout=timeout, env=self.env)
        except subprocess.TimeoutExpired:
            raise Fail(f'drivelink-cli {" ".join(map(str, command))}: no answer within {timeout} s') from None
        try:
            envelope = json.loads(run.stdout.strip().splitlines()[-1])
        except (ValueError, IndexError):
            raise Fail(f'drivelink-cli {" ".join(map(str, command))}: no JSON on stdout (exit {run.returncode}): '
                       f'{run.stderr.strip()}') from None
        if run.returncode != code or envelope.get('ok') != (code == 0):
            raise Fail(f'drivelink-cli {" ".join(map(str, command))}: exit {run.returncode}: '
                       f'{run.stdout.strip()} {run.stderr.strip()}')
        return envelope.get('data', envelope)

    def wait_online(self, timeout=20):
        """The agent refuses clients of a device it has not opened yet: retry `info` until it answers."""
        deadline = time.monotonic() + timeout
        while True:
            try:
                return self.call('info')
            except Fail as e:
                if time.monotonic() > deadline:
                    raise Fail(f'the device did not come online through the agent within {timeout} s: {e}') from None
                time.sleep(0.3)

    def arm_state(self):
        """0 disarmed, 1 armed, 2 fault (the next status frame of the device, at 10 Hz)."""
        return self.call('status')['arm_state']

    def wait_arm(self, want, timeout):
        """Poll the arm state until it is `want`. Returns (reached, seconds, last state)."""
        start = time.monotonic()
        state = None
        while True:
            state = self.arm_state()
            if state == want:
                return True, time.monotonic() - start, state
            if time.monotonic() - start >= timeout:
                return False, time.monotonic() - start, state
            time.sleep(0.05)

    def resolve(self, name, label):
        """The refs of a joint's controller instance: mode, duty_limit, and the mode enum."""
        instances = self.call('instances')
        found = [i for i in instances if i.get('label') == label]
        if len(found) != 1:
            raise Fail(f'joint {name}: {len(found)} instances labelled {label!r} (labels: '
                       f'{sorted(i.get("label") for i in instances)})')
        inst = found[0]
        items = {d['name']: d for d in self.call('items', inst['type'])}
        for need in ('mode', 'duty_limit'):
            if need not in items or items[need]['kind'] != 0:
                raise Fail(f'joint {name}: instance {label!r} (type {inst["type"]}) has no param {need!r}: '
                           f'this check needs controller.cascade_pid')
        base = f'{inst["type"]}:{inst["instance"]}'
        return JointRefs(name, label, f'{base}:{items["mode"]["id"]}', f'{base}:{items["duty_limit"]["id"]}',
                         self.enum_names(inst['type'], items['mode']['id']))

    def enum_names(self, type_, item):
        """{value: name} of an enum item (the `enums TYPE ITEM` listing), {} when it cannot be read."""
        try:
            data = self.call('enums', type_, item)
        except Fail:
            return {}
        rows = data if isinstance(data, list) else data.get('enums', data.get('values', []))
        names = {}
        for row in rows if isinstance(rows, list) else []:
            if isinstance(row, dict) and 'name' in row and 'value' in row:
                names[row['value']] = row['name']
        return names

    def mode(self, refs):
        """The mode param's name ('velocity', ...), read live."""
        raw = self.call('get', refs.mode)['typed_values'][0]
        if isinstance(raw, str):
            return raw
        return refs.mode_names.get(raw, {0: 'open_loop', 1: 'velocity', 2: 'position'}.get(raw, str(raw)))

    def duty_limit(self, refs):
        return float(self.call('get', refs.duty_limit)['typed_values'][0])

    def holder(self):
        """The agent's record of this device: (holder_id, holder_name, holder_kind) or None."""
        data = self.call('agent-devices', device=False)
        for d in data['devices']:
            if self.device in (d['alias'], d['device_id']):
                return d['holder_id'], d['holder_name'], d['holder_kind']
        return None

    def ensure_disarmed(self):
        """Last resort: DISARM (any client may) until the status says disarmed. Returns (ok, text)."""
        last = 'no reading'
        for _attempt in range(3):
            try:
                self.call('disarm', timeout=10)
                reached, took, state = self.wait_arm(0, 3.0)
            except Fail as e:
                last = str(e)
                time.sleep(0.5)
                continue
            if reached:
                return True, f'DISARM sent; arm state 0 after {took:.2f} s'
            last = f'arm state {state} {took:.1f} s after DISARM'
        return False, f'could not verify the device is disarmed ({last})'


class JointRefs:
    def __init__(self, name, label, mode, duty_limit, mode_names):
        self.name, self.label, self.mode, self.duty_limit, self.mode_names = name, label, mode, duty_limit, mode_names


# --------------------------------------------------------------------- ROS side

def private_ros_domain():
    """The ROS settings of a run on this PC alone, unless the environment has them."""
    if 'microsoft' in os.uname().release.lower() and not Path('/.dockerenv').exists():
        os.environ.setdefault('FASTDDS_BUILTIN_TRANSPORTS', 'SHM')  # WSL's network can drop DDS traffic
    os.environ.setdefault('ROS_DOMAIN_ID', str(secrets.randbelow(100) + 1))
    os.environ.setdefault('ROS_AUTOMATIC_DISCOVERY_RANGE', 'LOCALHOST')


def have_ros():
    if not shutil.which('ros2'):
        raise Fail('ros2 is not on PATH: source ROS first: source /opt/ros/$ROS_DISTRO/setup.bash')
    run = subprocess.run(['ros2', 'pkg', 'prefix', 'drivelink_hardware'], capture_output=True, text=True, timeout=60)
    if run.returncode != 0:
        raise Fail('the package drivelink_hardware is not found: source the workspace install space first '
                   '(source INSTALL_DIR/setup.bash after colcon build)')
    return run.stdout.strip()


def xml_escape(text):
    return (text.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('"', '&quot;'))


def make_urdf(args, token, name, commands=(), sensors=()):
    """The robot `name`: a wheel per --joint with its `commands` interfaces, then the lines of `sensors`."""
    p = [('agent', args.agent), ('device', args.device)]
    p.append(('token', token) if token is not None else ('token_file', args.token_file))
    p.append(('state_rate_hz', f'{args.state_rate:g}'))
    out = ['<?xml version="1.0"?>', f'<robot name="{name}">', '  <link name="base_link"/>']
    # ros2_control wants every joint of the block to exist in the URDF.
    for joint, _ in args.joint:
        out += [f'  <link name="{joint}_link"/>', f'  <joint name="{joint}" type="continuous">',
                f'    <parent link="base_link"/><child link="{joint}_link"/><axis xyz="0 1 0"/>', '  </joint>']
    out += [f'  <ros2_control name="{HW_NAME}" type="system">', '    <hardware>',
            f'      <plugin>{PLUGIN}</plugin>']
    out += [f'      <param name="{k}">{xml_escape(v)}</param>' for k, v in p]
    out.append('    </hardware>')
    for joint, label in args.joint:
        out += [f'    <joint name="{joint}">', f'      <param name="instance">{xml_escape(label)}</param>']
        out += [f'      <command_interface name="{k}"/>' for k in commands]
        out += ['      <state_interface name="position"/>', '      <state_interface name="velocity"/>', '    </joint>']
    return '\n'.join([*out, *sensors, '  </ros2_control>', '</robot>', ''])


def manager_yaml(args):
    """The controller_manager's lines of the controller file, with the joint state broadcaster."""
    return ['controller_manager:', '  ros__parameters:', f'    update_rate: {int(round(args.state_rate))}',
            '    joint_state_broadcaster:', '      type: joint_state_broadcaster/JointStateBroadcaster']


def start_control_node(yaml_path):
    return Proc('ros2_control_node', ['ros2', 'run', 'controller_manager', 'ros2_control_node',
                                      '--ros-args', '--params-file', str(yaml_path)])


def component_active(probe):
    """Whether the plugin's component is active; False while the controller_manager doesn't answer."""
    try:
        return any(c.name == HW_NAME and c.state.label == 'active' for c in probe.hardware_components(timeout=2))
    except Fail:
        return False


def run_spawner(names, yaml_path, node, *options, timeout=60):
    """The controller_manager's spawner for `names`, bounded."""
    what = f'spawner {" ".join(names)}'
    spawner = Proc(f'spawner-{names[0]}', [
        'ros2', 'run', 'controller_manager', 'spawner', *names, *options, '-c', '/controller_manager',
        '--controller-manager-timeout', '40', '--param-file', str(yaml_path)])
    deadline = time.monotonic() + timeout
    while spawner.alive() and time.monotonic() < deadline and node.alive():
        time.sleep(0.2)
    if spawner.alive():
        spawner.stop()
        raise Fail(f'{what} did not finish within {timeout} s:\n' + spawner.tail())
    if spawner.p.returncode != 0:
        raise Fail(f'{what} failed ({spawner.p.returncode}):\n{spawner.tail()}\n'
                   f'ros2_control_node:\n{node.tail(40)}')


class Probe:
    """rclpy node: /robot_description, /joint_states, the command topics, the controller_manager services.

    `urdf` None publishes no description; `controllers` get a command topic each."""

    def __init__(self, name, urdf=None, controllers=()):
        import rclpy
        from rclpy.signals import SignalHandlerOptions
        from rclpy.executors import SingleThreadedExecutor
        from rclpy.qos import QoSProfile, DurabilityPolicy, ReliabilityPolicy, HistoryPolicy
        from std_msgs.msg import String, Float64MultiArray
        from sensor_msgs.msg import JointState
        self.rclpy, self.Float64MultiArray = rclpy, Float64MultiArray
        # rclpy's own SIGINT handler would shut the context down under the checks; Ctrl-C is ours.
        rclpy.init(signal_handler_options=SignalHandlerOptions.NO)
        self.node = rclpy.create_node(name)
        if urdf is not None:
            latched = QoSProfile(depth=1, durability=DurabilityPolicy.TRANSIENT_LOCAL,
                                 reliability=ReliabilityPolicy.RELIABLE, history=HistoryPolicy.KEEP_LAST)
            self.pub = self.node.create_publisher(String, '/robot_description', latched)
            msg = String()
            msg.data = urdf
            self.pub.publish(msg)
        self.command_pubs = {c: self.node.create_publisher(Float64MultiArray, f'/{c}/commands', 10)
                             for c in controllers}
        self.lock = threading.Lock()
        self.joints = []   # (monotonic receive time, {'name', 'position', 'velocity'})
        self.node.create_subscription(JointState, '/joint_states', self._joint, 100)
        self.executor = SingleThreadedExecutor()
        self.executor.add_node(self.node)
        self.stop = False
        self.thread = threading.Thread(target=self._spin, daemon=True)
        self.thread.start()

    def _spin(self):
        while not self.stop:
            self.executor.spin_once(timeout_sec=0.05)

    def _joint(self, m):
        with self.lock:
            self.joints.append((time.monotonic(), {'name': list(m.name), 'position': list(m.position),
                                                   'velocity': list(m.velocity)}))

    def mark(self):
        with self.lock:
            return len(self.joints)

    def since(self, mark):
        with self.lock:
            return list(self.joints[mark:])

    def latest_joint(self):
        with self.lock:
            return self.joints[-1][1] if self.joints else None

    def publish(self, controller, values):
        msg = self.Float64MultiArray()
        msg.data = [float(v) for v in values]
        self.command_pubs[controller].publish(msg)

    def call(self, srv, name, request, timeout):
        client = self.node.create_client(srv, name)
        try:
            if not client.wait_for_service(timeout_sec=timeout):
                raise Fail(f'{name} is not available')
            future = client.call_async(request)
            deadline = time.monotonic() + timeout
            while not future.done():
                if time.monotonic() > deadline:
                    raise Fail(f'{name} did not answer within {timeout:g} s')
                time.sleep(0.01)
            return future.result()
        finally:
            self.node.destroy_client(client)

    def hardware_components(self, timeout=10):
        from controller_manager_msgs.srv import ListHardwareComponents
        return self.call(ListHardwareComponents, '/controller_manager/list_hardware_components',
                         ListHardwareComponents.Request(), timeout).component

    def controllers(self, timeout=10):
        from controller_manager_msgs.srv import ListControllers
        return self.call(ListControllers, '/controller_manager/list_controllers',
                         ListControllers.Request(), timeout).controller

    def switch(self, activate, deactivate, timeout=15):
        """The switch_controllers service, STRICT. Returns (ok, message)."""
        from controller_manager_msgs.srv import SwitchController
        req = SwitchController.Request()
        req.activate_controllers, req.deactivate_controllers = list(activate), list(deactivate)
        req.strictness = SwitchController.Request.STRICT
        req.activate_asap = False
        req.timeout.sec, req.timeout.nanosec = 10, 0
        res = self.call(SwitchController, '/controller_manager/switch_controller', req, timeout)
        return res.ok, res.message

    def close(self):
        self.stop = True
        self.thread.join(timeout=2)
        try:
            self.executor.shutdown()
            self.node.destroy_node()
            self.rclpy.shutdown()
        except Exception:
            pass


# ------------------------------------------------------------- a check's main()

def parse_pair(text):
    if '=' not in text or text.startswith('=') or text.endswith('='):
        raise argparse.ArgumentTypeError(f'expected NAME=LABEL, got {text!r}')
    name, label = text.split('=', 1)
    return name, label


def add_arguments(ap):
    """The options of a check on named joints."""
    env = os.environ.get
    ap.add_argument('--agent', default='tcp://127.0.0.1:47620')
    ap.add_argument('--device', help='device alias or hex id behind the agent')
    ap.add_argument('--token')
    ap.add_argument('--token-file', default='/etc/drivelink/token')
    ap.add_argument('--joint', type=parse_pair, action='append', default=[], metavar='NAME=LABEL')
    ap.add_argument('--state-rate', type=float, default=100, help='controller_manager update_rate and state_rate_hz')
    ap.add_argument('--report', help='write every measured value and verdict here as JSON')
    ap.add_argument('--mock', action='store_true', help='run against drivelink-vdev behind drivelink-agent')
    ap.add_argument('--vdev', default=env('DRIVELINK_VDEV'))
    ap.add_argument('--agent-bin', dest='agent_bin', default=env('DRIVELINK_AGENT'))
    ap.add_argument('--cli', default=env('DRIVELINK_CLI') or shutil.which('drivelink-cli'))


def start_mock_wheels(args, tmp, **layout):
    """start_mock() on a private ROS domain, with --agent, --device and --joint set to it. Returns the token."""
    token = secrets.token_hex(12)
    private_ros_domain()
    args.agent, args.device = start_mock(args, tmp, token, **layout)
    args.joint = [('left_wheel', 'left'), ('right_wheel', 'right')]
    return token


def require_device(args):
    if not args.joint:
        raise Fail('give at least one --joint NAME=LABEL (or --mock)')
    if not args.device:
        raise Fail('--device ALIAS_OR_ID is required (or --mock)')


def raise_on_signals():
    """Ctrl-C and SIGTERM interrupt the run, also when it started in the background (SIGINT ignored)."""
    def interrupt(*_):
        raise KeyboardInterrupt()
    signal.signal(signal.SIGINT, interrupt)
    signal.signal(signal.SIGTERM, interrupt)


def run_check(name, args, body, fields, cleanup=None):
    """Run body(tmp) and `cleanup`, both True when they passed, and stop every child. Returns the exit code.

    The report has the results and fields(), read after the run."""
    started = time.monotonic()
    ok = False
    raise_on_signals()
    with tempfile.TemporaryDirectory(prefix='drivelink-ros-check-') as tmp:
        try:
            print(f'plugin package: {have_ros()}', flush=True)
            ok = body(Path(tmp))
        except Fail as failure:
            print(f'FAIL {failure}', file=sys.stderr, flush=True)
            RESULTS.append({'check': 'setup', 'verdict': 'FAIL', 'detail': str(failure), 'values': {}})
        except KeyboardInterrupt:
            print('interrupted', file=sys.stderr, flush=True)
            RESULTS.append({'check': 'run', 'verdict': 'FAIL', 'detail': 'interrupted', 'values': {}})
        finally:
            if cleanup is not None:
                # The cleanup is bounded; a second Ctrl-C must not cut it short.
                signal.signal(signal.SIGINT, signal.SIG_IGN)
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
                try:
                    ok = cleanup() and ok
                except Exception as e:
                    ok = False
                    print(f'FAIL cleanup raised {e!r}', file=sys.stderr, flush=True)
            stop_all()
    verdict = 'PASS' if ok else 'FAIL'
    print(f'{verdict} {name} ({len(RESULTS)} results, {time.monotonic() - started:.0f} s)', flush=True)
    if args.report:
        Path(args.report).parent.mkdir(parents=True, exist_ok=True)
        Path(args.report).write_text(json.dumps({
            'verdict': verdict, 'mock': args.mock, 'agent': args.agent, 'device': args.device, **fields(),
            'checks': RESULTS}, indent=2) + '\n')
    return 0 if ok else 1
