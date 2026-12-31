"""IMU signals and persistent calibration through the descriptor-driven CLI.

--modules real requires a UART endpoint and the --model sensor (BNO055 by
default, or an MPU6050) on --sda/--scl; the default address follows the model.
--modules sim runs the real imu.i2c on vdev's simulated sensors (imu_i2c I4):
it needs vdev's --scenario-file, through which it turns the motion and unplugs
and replugs the sensor. --missing-sensor checks clean failure instead (an unplugged sensor on
vdev). --recovery (MPU6050) asks the operator to unplug and replug the
breakout, or does it through the scenario file on vdev, where it also resets
the sensor and makes its transfers and the bus fail. noise_checks() is for the
HIL suite: the bias and the tilt with vdev's noise on. Requires a clean
loops-only layout and idle groups; restores the original saved
layout/settings. Real calibration quality and movement accuracy must be
checked with the attached sensor in the HW campaign.
"""
import argparse
import json
import math
import struct
import sys
import time

from bench import CliError, Device, is_serial, is_vdev, preflight, preserve_layout, wait_until
from bench.scenario import send
from aux_smoke import wiring


I2C, IMU = 0x41, 48  # bus.i2c, imu.i2c
# imu.i2c models (imu_i2c/D-27, I3): the default address and the InitFailed
# stages that a missing sensor reports.
DEFAULT_ADDRESS = {'bno055': 0x28, 'mpu6050': 0x68}
MISSING_STAGES = {'bno055': (2, 3), 'mpu6050': (5,)}
INIT_FAILED, READ_FAILED, REINIT, STALLED = 1, 2, 4, 6  # imu_i2c diag codes
BUS_FAULT, TRANSFER_ABORTED, TIMEOUTS, RECOVERIES = 3, 5, 6, 7  # bus_i2c diag codes
ACTIVE = 2  # diag entry state bit: the condition is active now
# Fused Euler, quaternion, linear_accel and gravity; accel, gyro, temperature; yaw relative (imu_i2c/D-45).
MPU6050_AVAILABLE = 0x2BF
GYRO_BIAS = ('mpu6050.gyro_bias_x', 'mpu6050.gyro_bias_y', 'mpu6050.gyro_bias_z')
INVALID_ARGUMENT, WRONG_MODEL = 1, 75  # action result and detail
BUSY, SENSOR_MOVING = 5, 82
STANDARD_GRAVITY = 9.80665
RESET_TRIES = 10  # simulated resets allowed until one is noticed as a stall
SIM_RATE = 0.1  # vdev's default yaw rate, rad/s (imu_i2c/D-40)
SIM_FAST_RATE = 1.0  # faster than any gyro bias, rad/s
# The MPU6050's noise at `imu-noise 1`, from its datasheet (firmware/components/i2c_sim/README.md, Noise).
NOISE_HZ = 44  # the bandwidth of the default mpu6050.dlpf
GYRO_NOISE = math.radians(0.005) * math.sqrt(NOISE_HZ)  # rad/s rms
ACCEL_NOISE = 400e-6 * math.sqrt(NOISE_HZ)  # g rms
GYRO_STEP = math.radians(1 / 65.5)  # one count at the default gyro_range, rad/s
BIAS_SAMPLES = 160  # what calibrate_gyro_bias averages (imu_i2c/D-61)
MEAN_SAMPLES = 40
# Non-default MPU6050 params for the SAVE/reboot readback: (CLI text, value).
MPU6050_PARAMS = {'mpu6050.gyro_range': ('dps_1000', 2), 'mpu6050.accel_range': ('g_8', 2),
                  'mpu6050.dlpf': ('hz_21', 4), 'mpu6050.sample_rate_div': ('9', 9),
                  'mpu6050.gyro_bias_z': ('0.001', 0.001)}
# The live one of them: a set batch stays in one domain (CrossLoopBatch), so it
# goes in its own set, after the reboot-required ones.
MPU6050_LIVE = {'mpu6050.gyro_bias_z'}


PORT_BACK_S = 15  # a USB port goes away at the reboot and comes back


def boot_stages(cli, type_, instance, *, baud=None):
    """The InitFailed stages of an instance in the `boot_records`; none if they went unobserved."""
    return [record.get('arg0') for record in boot_records(cli, baud=baud)
            if (record.get('source'), record.get('instance'), record.get('code')) == (type_, instance, INIT_FAILED)]


def boot_records(cli, frames=100, *, baud=None):
    """The diag records that reach the host right after REBOOT.

    They follow the Boot event at once, so `events` must be listening by then:
    it goes on over a Boot event that meets its first request. Passing the
    device's fixed serial `baud` skips rate probing (~1.4-2 s during boot). A
    read that the reboot cut off, or that found no port, is started again."""
    records, deadline = [], time.monotonic() + PORT_BACK_S
    kwargs = {'baud': baud} if baud else {}
    while True:
        try:
            done = cli._run(('events', frames), frames + 30, **kwargs)
        except CliError as error:
            if error.exit_code is None:  # it ran, and too few frames came
                return records
            finished, output = False, ''
        else:
            finished, output = done.returncode == 0, done.stdout
        for line in output.splitlines():
            try:
                frame = json.loads(line)
            except json.JSONDecodeError:
                continue
            data = frame.get('data') if isinstance(frame, dict) else None
            if isinstance(data, dict) and data.get('kind') == 1:
                records.append(data)
        if finished or time.monotonic() >= deadline:
            return records
        time.sleep(.05)


def file_scenario(path):
    """A scenario sender for vdev's --scenario-file when only the file is shared.

    (integration.py passes Vdev.scenario, which reads vdev's stdout.)"""
    return lambda action: send(path, action)


def run(cli_path, endpoint, modules, missing_sensor=False, sda=8, scl=9, address=None, stack_wait=0,
        calibration_wait=0, skip_calibration=False, unit=0, model='bno055', recovery=False, scenario=None,
        cli=None, noise=False):
    """`cli`: a connected device instead of one on `endpoint`, for a board whose port changes at a reboot.
    `noise`: only `noise_checks`, on vdev's MPU6050."""
    if model not in DEFAULT_ADDRESS:
        raise RuntimeError(f'unknown model {model}; no configuration was changed')
    if modules not in ('real', 'sim'):
        raise RuntimeError(f'unknown modules {modules}; no configuration was changed')
    if recovery and (model != 'mpu6050' or missing_sensor):
        raise RuntimeError('--recovery requires --model mpu6050 with the sensor attached; no configuration was changed')
    if noise and (model != 'mpu6050' or modules != 'sim' or missing_sensor or recovery):
        raise RuntimeError('noise requires --modules sim --model mpu6050; no configuration was changed')
    if modules == 'sim' and scenario is None:
        raise RuntimeError('--modules sim requires vdev\'s --scenario-file; no configuration was changed')
    if address is None:
        address = DEFAULT_ADDRESS[model]
    cli = cli or Device(cli_path, endpoint)
    info, snapshot = preflight(cli)
    if modules == 'real' and is_vdev(info):
        raise RuntimeError('vdev has no physical IMU bus; no configuration was changed')
    if modules == 'sim' and not is_vdev(info):
        raise RuntimeError('--modules sim needs vdev\'s simulated sensors; no configuration was changed')
    type_ = IMU
    types = cli('types')
    if not all(any(t['type'] == needed for t in types) for needed in (IMU, I2C)):
        raise RuntimeError('imu.i2c or bus.i2c unavailable; no configuration was changed')
    if modules == 'real' and not is_serial(cli.endpoint):
        raise RuntimeError('real modules require UART; no configuration was changed')
    sensor = next(loop for loop in info['loops'] if not loop['realtime'])
    items = {i['name']: i['id'] for i in cli('items', type_)}
    assert all(n in items for n in ('yaw', 'quaternion.w', 'valid', 'sample_age_us', 'calibration_write'))
    if 'bus' not in items:
        raise RuntimeError('shared I2C IMU descriptors unavailable; no configuration was changed')
    if model != 'bno055' and not all(n in items for n in ('model', *MPU6050_PARAMS)):
        raise RuntimeError(f'model {model} unavailable on this firmware; no configuration was changed')
    bus_items = {i['name']: i['id'] for i in cli('items', I2C)}
    instance = None
    def ref(name):
        return f'{type_}:{instance}:{items[name]}'
    def action(name, *args, **kwargs):
        return cli('action', ref(name), *args, **kwargs)
    def stream_frame(names):
        cli('sub-clear', 0)
        cli('sub-config', 0, sensor['id'], max(1, sensor['rate_hz']//20), *(ref(n) for n in names))
        return cli('sub-stream', 0)
    def stream(names):
        return stream_frame(names)['typed_values']
    def wait_dirty(expected):
        # A new subscription epoch yields a device-time boundary after the
        # action/reboot. Discard queued status older than that sample.
        boundary = stream_frame(['actual_mode'])['timestamp_us']
        def status_matches():
            status = cli('status')
            return status['timestamp_us'] >= boundary and bool(status['flags'] & 8) == expected

        wait_until(status_matches, ('IMU dirty status', expected, boundary), timeout=15)

    snapshot.temporary = [(I2C, 'imu_bus'), (type_, 'imu_smoke')]
    # Calibration refs belong to this new instance. Removing it restores the
    # original loops-only layout and drops the temporary calibration settings.
    with preserve_layout(cli, info, snapshot, message='PASS IMU smoke restored original layout and settings'):
        if modules == 'sim':
            # A freshly reset sensor on the default motion: the BNO055's
            # levels read 0 until calibration is applied (imu_i2c/D-41).
            scenario(f'imu-motion {SIM_RATE}')
            scenario(f'imu-reset {unit} {address:#x}')
        bus = cli('add', I2C, 'imu_bus', sensor['id'])['instance']
        instance = cli('add', type_, 'imu_smoke', sensor['id'])['instance']
        cli('set', *(f'{I2C}:{bus}:{bus_items[name]}={value}'
                     for name, value in {'sda': sda, 'scl': scl, 'unit': unit}.items()),
            f'{ref("bus")}={wiring(I2C, bus)}',
            f'{ref("address")}={address}',
            *([f'{ref("model")}={model}'] if model != 'bno055' else []))
        if missing_sensor:
            if modules == 'sim':
                scenario(f'i2c-unplug {unit} {address:#x}')
            cli('save')
            baud = cli.link_baud()
            cli('reboot')
            stages = boot_stages(cli, type_, instance, baud=baud)
            cli.connect()
            records = cli('instances')
            assert any(r['type'] == I2C and r['instance'] == bus and r['state'] == 0 for r in records), records
            assert next(r for r in records if r['type'] == type_)['state'] != 0, records
            cli('cmd-config', 0, 0)
            assert cli('arm', code=5)['detail'] == 32
            entries = cli('diag-entries')
            assert any(e['source'] == type_ and e['code'] == INIT_FAILED for e in entries), entries
            assert all(stage in MISSING_STAGES[model] for stage in stages), (model, stages)
            if modules == 'sim':
                scenario(f'i2c-replug {unit} {address:#x}')
            seen = f'stage {stages[-1]}' if stages else 'stage not observed (the boot record did not arrive)'
            print(f'PASS {modules} IMU missing sensor ({model}): failed instance, InitFailed {seen} and ARM refused')
            if stack_wait: time.sleep(stack_wait)
            return
        cli.reboot()
        if noise:
            noise_checks(cli, ref, action, stream, scenario)
            return
        if modules == 'sim':
            motion_checks(cli, model, stream_frame, scenario)
        if model == 'mpu6050':
            if modules == 'sim':
                bias_motion_check(cli, ref, action, stream, scenario)
                scenario('imu-motion 0')  # the checks below expect a sensor at rest
            mpu6050_checks(cli, instance, items, ref, action, stream, recovery,
                           sim_recovery=(lambda: sim_unplug(scenario, unit, address)) if modules == 'sim' else None)
            if modules == 'sim' and recovery:
                sim_faults(cli, bus, instance, stream, scenario, unit, address)
            if modules == 'sim':
                scenario(f'imu-motion {SIM_RATE}')
            if stack_wait: time.sleep(stack_wait)
            return
        names = ['valid','sample_count','quaternion.w','gyro.z','gravity.z','temperature','sample_age_us']
        values = stream(names)
        assert values[0] and values[1] > 0 and all(math.isfinite(v) for v in values[2:]), values
        assert abs(values[2]) <= 1.01 and abs(values[4]) <= 20 and -40 <= values[5] <= 85, values
        assert values[6] < 1000000, values
        levels = ['calibration_status.'+n for n in ('sys','gyro','accel','mag')]
        if modules == 'sim':
            assert stream(levels) == [0, 0, 0, 0], ('levels before calibration', stream(levels))
            divisor_check(cli, ref, stream)
        if modules == 'real' and skip_calibration:
            print('Real BNO055: calibration gate skipped; profile checks use the uncalibrated offsets.', flush=True)
        elif modules == 'real':
            deadline = time.monotonic()+calibration_wait
            print('Real BNO055: calibrate gyro at rest, then move through accel orientations and magnetometer motions; waiting for levels 3/3/3/3.', flush=True)
            shown = 0
            while True:
                last = stream(['valid','actual_mode','sample_age_us',*levels])
                if last[0] and last[1] == 12 and last[2] < 1000000 and last[3:] == [3,3,3,3]: break
                if time.monotonic() >= shown:
                    left = max(0, deadline-time.monotonic())
                    print('levels sys/gyro/accel/mag: {}/{}/{}/{} ({:.0f} s left)'.format(*last[3:], left), flush=True)
                    shown = time.monotonic()+5
                if time.monotonic() >= deadline:
                    raise AssertionError(('real sensor not fully calibrated; rerun with --calibration-wait SECONDS',last))
                time.sleep(.25)
        # CONFIG prevents the sensor's automatic calibration routine from
        # replacing offsets/radii during exact hardware readback checks.
        action('set_mode', 0)
        # Never overwrite the physical sensor with synthetic calibration.
        initial = action('calibration_read')['blob_hex']
        assert len(bytes.fromhex(initial)) == 42
        if modules == 'sim':
            payload = struct.pack('<BB20h', 1, 1, *range(1,21)).hex()
        else:
            payload = initial
        action('calibration_write', '--blob', payload)
        wait_dirty(True)
        cal_refs = [ref(n) for n in items if n.startswith('calibration.')]
        before = cli('get', *cal_refs)['typed_values']
        action('calibration_write', '--blob', '00', code=5)
        assert cli('get', *cal_refs)['typed_values'] == before
        action('calibration_apply')
        applied = action('calibration_read')['blob_hex']
        assert applied == payload, (applied, payload)
        # Restore at boot into CONFIG too, so readback proves application
        # before the fusion algorithm is permitted to recalibrate.
        cli('set', f'{ref("startup_mode")}=0')
        cli.reboot()
        wait_dirty(False)
        assert cli('get', *cal_refs)['typed_values'] == before
        assert action('calibration_read')['blob_hex'] == payload
        # CONFIG exposes invalid data; a paused mode change restores streaming.
        action('set_mode', 0)
        assert stream(['valid','actual_mode'])[0:2] == [False, 0]
        action('set_mode', 12)
        assert stream(['valid','actual_mode'])[0:2] == [True, 12]
        if modules == 'sim':
            assert stream(levels) == [3, 3, 3, 3], ('levels after calibration', stream(levels))
        print(f'PASS IMU signals ({modules}), paused calibration, rejection, SAVE/reboot restore and modes')
        if stack_wait: time.sleep(stack_wait)


def motion_checks(cli, model, stream_frame, scenario):
    """vdev's simulated motion (imu_i2c/D-40): gyro.z at the rate, the yaw turning at it
    over device time (the MPU6050's is fused on the controller), and a stopped gyro at rate 0."""
    names = ['valid', 'gyro.z', 'yaw', 'accel.z']
    first = wait_until(lambda: (f := stream_frame(names))['typed_values'][0] and f, 'valid simulated samples', timeout=10)
    time.sleep(1.5)
    second = stream_frame(names)
    for frame in (first, second):
        valid, gyro_z, _yaw, accel_z = frame['typed_values']
        assert valid and math.isclose(gyro_z, SIM_RATE, rel_tol=.05), ('gyro.z', frame)
        assert abs(accel_z - STANDARD_GRAVITY) <= .2, ('accel.z', frame)
    dt = (second['timestamp_us'] - first['timestamp_us']) / 1e6
    turned = math.remainder(second['typed_values'][2] - first['typed_values'][2], 2 * math.pi)
    assert dt > 0.5 and abs(turned / dt - SIM_RATE) <= .3 * SIM_RATE, ('yaw rate', turned, dt)
    scenario('imu-motion 0')
    wait_until(lambda: abs(stream_frame(['gyro.z'])['typed_values'][0]) < 1e-3, 'gyro.z at rest', timeout=10)
    scenario(f'imu-motion {SIM_RATE}')
    wait_until(lambda: math.isclose(stream_frame(['gyro.z'])['typed_values'][0], SIM_RATE, rel_tol=.05),
               'gyro.z turning again', timeout=10)
    print(f'PASS simulated {model} follows the motion: gyro.z {SIM_RATE} rad/s, 0 at rest, yaw turning at the rate', flush=True)


def divisor_check(cli, ref, stream):
    """Divisors apply to the published value: accel_scale_z 2 halves accel.z."""
    before = sum(stream(['accel.z'])[0] for _ in range(5)) / 5
    cli('set', f'{ref("calibration.accel_scale_z")}=2')
    halved = sum(stream(['accel.z'])[0] for _ in range(5)) / 5
    cli('set', f'{ref("calibration.accel_scale_z")}=1')
    assert abs(halved - before / 2) <= max(0.2, abs(before) * .05), ('accel_scale_z 2', before, halved)
    return before, halved


def sim_unplug(scenario, unit, address):
    """The recovery's unplug and replug on vdev, through the scenario file."""
    scenario(f'i2c-unplug {unit} {address:#x}')
    yield 'unplugged'
    scenario(f'i2c-replug {unit} {address:#x}')
    yield 'replugged'


def bias_motion_check(cli, ref, action, stream, scenario):
    """calibrate_gyro_bias on vdev's turning sensor (imu_i2c/D-61): refused at a rate no bias has, with the
    params unchanged; a slow steady turn can't be told from a bias and becomes one."""
    refs = [ref(name) for name in GYRO_BIAS]
    scenario(f'imu-motion {SIM_FAST_RATE}')
    refused = action('calibrate_gyro_bias', code=5)
    assert (refused['result'], refused['detail']) == (BUSY, SENSOR_MOVING), refused
    assert cli('get', *refs)['typed_values'] == [0, 0, 0], 'the bias after a refusal'
    wait_until(lambda: (v := stream(['valid', 'gyro.z']))[0] and math.isclose(v[1], SIM_FAST_RATE, rel_tol=.05),
               'samples after the refusal', timeout=10)
    scenario(f'imu-motion {SIM_RATE}')
    action('calibrate_gyro_bias')
    bias = cli('get', *refs)['typed_values']
    assert abs(bias[0]) < 1e-3 and abs(bias[1]) < 1e-3 and math.isclose(bias[2], SIM_RATE, rel_tol=.05), bias
    wait_until(lambda: (v := stream(['valid', 'gyro.z']))[0] and abs(v[1]) < 1e-3, 'gyro.z less the bias', timeout=10)
    cli('set', *(f'{r}=0' for r in refs))
    print(f'PASS calibrate_gyro_bias refuses {SIM_FAST_RATE} rad/s (SensorMoving) and measures {bias[2]:.4f} rad/s',
          flush=True)


def noise_checks(cli, ref, action, stream, scenario):
    """calibrate_gyro_bias and the fused tilt of vdev's MPU6050 with its datasheet's noise, gyro offset and drift
    (simulation/D-66). The limits follow from the figures, at 5 sigma."""
    axes = ('gyro.x', 'gyro.y', 'gyro.z')
    refs = [ref(name) for name in GYRO_BIAS]

    def mean_rates():
        rows = [stream(['valid', *axes]) for _ in range(MEAN_SAMPLES)]
        assert all(row[0] for row in rows), rows
        return [sum(row[1 + axis] for row in rows) / len(rows) for axis in range(3)]

    scenario('imu-motion 0')
    scenario('imu-noise 1')
    try:
        # Two means of independent samples and the rounding to counts; the offset drifts less than a count meanwhile.
        limit = 5 * GYRO_NOISE * math.sqrt(1 / BIAS_SAMPLES + 1 / MEAN_SAMPLES) + GYRO_STEP
        before = mean_rates()
        assert max(map(abs, before)) > 2 * limit, ('no gyro offset to take away', before)
        action('calibrate_gyro_bias')
        bias = cli('get', *refs)['typed_values']
        wait_until(lambda: stream(['valid'])[0], 'samples after the calibration', timeout=10)
        after = mean_rates()
        assert max(map(abs, after)) < limit, ('mean rate less the bias', after, limit, bias)

        # The sensor lies level. The fused tilt is nowhere worse than that of a single accel sample.
        limit_tilt = math.degrees(5 * ACCEL_NOISE)
        tilts = []
        for _ in range(MEAN_SAMPLES):
            gravity = stream(['gravity.x', 'gravity.y', 'gravity.z'])
            tilts.append(math.degrees(math.atan2(math.hypot(*gravity[:2]), gravity[2])))
        assert max(tilts) < limit_tilt, ('the fused tilt of a level sensor', max(tilts), limit_tilt)

        scenario(f'imu-motion {SIM_FAST_RATE}')
        refused = action('calibrate_gyro_bias', code=5)
        assert (refused['result'], refused['detail']) == (BUSY, SENSOR_MOVING), refused
        assert cli('get', *refs)['typed_values'] == bias, 'the bias after a refusal'
    finally:
        scenario('imu-noise 0')
        scenario(f'imu-motion {SIM_RATE}')
    print('PASS simulated MPU6050 with noise: mean rate {:.4f} rad/s before and {:.5f} after the bias calibration '
          '(limit {:.5f}), tilt at most {:.2f}° (limit {:.2f}°), a turning sensor refused'
          .format(max(map(abs, before)), max(map(abs, after)), limit, max(tilts), limit_tilt), flush=True)


def mpu6050_orientation(cli, ref, action, stream):
    """The fused orientation at rest, once calibrate_gyro_bias has set the bias (imu_i2c/D-61).

    The tilt is compared with the measured accel, so the breakout may lie at any angle."""
    names = ['valid', 'quaternion.w', 'quaternion.x', 'quaternion.y', 'quaternion.z', 'gravity.x', 'gravity.y',
             'gravity.z', 'accel.x', 'accel.y', 'accel.z', 'linear_accel.x', 'linear_accel.y', 'linear_accel.z']
    action('calibrate_gyro_bias')
    bias = cli('get', *(ref(name) for name in GYRO_BIAS))['typed_values']
    # Before the action a good sensor may read up to 20 °/s (PS-MPU-6000A §6.1).
    gyro = math.hypot(*stream(['gyro.x', 'gyro.y', 'gyro.z']))
    assert gyro < 0.1, ('|gyro| at rest, less the bias', gyro, bias)

    def settled():
        values = stream(names)
        gravity, accel = values[5:8], values[8:11]
        cosine = (sum(g * a for g, a in zip(gravity, accel, strict=True)) /
                  max(1e-9, math.hypot(*gravity) * math.hypot(*accel)))
        tilt = math.degrees(math.acos(max(-1.0, min(1.0, cosine))))
        return (values, tilt) if values[0] and tilt < 2.0 else None
    # The action takes the tilt again, so nothing is left of what the bias caused.
    values, tilt = wait_until(settled, 'the fused tilt within 2 degrees of the accel', timeout=30, interval=.5)
    assert abs(math.hypot(*values[1:5]) - 1) < 1e-3, ('quaternion norm', values[1:5])
    assert abs(math.hypot(*values[5:8]) - STANDARD_GRAVITY) < 0.02, ('|gravity|', values[5:8])
    assert math.hypot(*values[11:14]) < 1.0, ('|linear_accel| at rest', values[11:14])
    print('PASS MPU6050 orientation: gyro bias {:.4f} {:.4f} {:.4f} rad/s measured, tilt {:.2f}° from the accel, |linear_accel| {:.2f} m/s²'
          .format(*bias, tilt, math.hypot(*values[11:14])), flush=True)


def mpu6050_checks(cli, instance, items, ref, action, stream, recovery, sim_recovery=None):
    """The real MPU6050 at rest (imu_i2c I3 step 8)."""
    records = cli('instances')
    assert next(r for r in records if r['type'] == 48 and r['instance'] == instance)['state'] == 0, records
    names = ['valid', 'sample_count', 'available', 'accel.x', 'accel.y', 'accel.z',
             'gyro.x', 'gyro.y', 'gyro.z', 'temperature', 'sample_age_us']
    first = stream(names)
    second = wait_until(lambda: (v := stream(names))[1] > first[1] and v, 'MPU6050 sample_count advancing')
    for values in (first, second):
        assert values[0] and values[1] > 0 and values[10] < 1000000, values
        assert values[2] == MPU6050_AVAILABLE, ('available', values[2])
        accel = math.hypot(*values[3:6])
        assert abs(accel - STANDARD_GRAVITY) <= 1.0, ('|accel| at rest', accel, values)
        assert 0 <= values[9] <= 60, ('temperature', values[9])
    print('PASS MPU6050 started: valid fresh samples, |accel| {:.2f} m/s², |gyro| {:.3f} rad/s, {:.1f} °C, available 0x{:03X}'
          .format(math.hypot(*second[3:6]), math.hypot(*second[6:9]), second[9], second[2]), flush=True)
    mpu6050_orientation(cli, ref, action, stream)
    # A BNO055 action on another model answers WrongModel, with nothing sent.
    refused = action('set_mode', 0, code=5)
    assert (refused['result'], refused['detail']) == (INVALID_ARGUMENT, WRONG_MODEL), refused
    before, halved = divisor_check(cli, ref, stream)
    print(f'PASS MPU6050 refuses a BNO055 action (WrongModel); accel_scale_z 2: accel.z {before:.2f} -> {halved:.2f}')
    # SAVE, reboot and readback of the MPU6050 params.
    refs = [ref(n) for n in MPU6050_PARAMS]
    for live in (False, True):
        cli('set', *(f'{ref(name)}={text}' for name, (text, _) in MPU6050_PARAMS.items()
                     if (name in MPU6050_LIVE) == live))
    cli.reboot()
    read = cli('get', *refs)['typed_values']
    expected = [value for _, value in MPU6050_PARAMS.values()]
    assert all(v in (text, value) or (isinstance(v, (int, float)) and math.isclose(v, value, rel_tol=1e-6))
               for v, (text, value) in zip(read, MPU6050_PARAMS.values(), strict=True)), (read, expected)
    assert stream(['valid'])[0], 'MPU6050 samples after the reboot'
    print('PASS MPU6050 params saved, rebooted and read back; samples valid with them')
    if recovery:
        mpu6050_recovery(cli, instance, stream, sim_recovery() if sim_recovery else None)


def diag_entry(cli, source, instance, code):
    return next((e for e in cli('diag-entries') if (e['source'], e['instance'], e['code']) == (source, instance, code)),
                {'state': 0, 'count': 0})


def wait_recovered(cli, instance, stream, what, timeout):
    """Valid samples that keep coming, with ReadFailed and Stalled cleared."""
    def recovered():
        first = stream(['valid', 'sample_count'])
        time.sleep(.3)
        second = stream(['valid', 'sample_count'])
        return (first[0] and second[0] and second[1] > first[1] and
                not any(diag_entry(cli, 48, instance, code)['state'] & ACTIVE for code in (READ_FAILED, STALLED)))
    wait_until(recovered, f'valid samples, with ReadFailed and Stalled cleared, after {what}', timeout=timeout,
               interval=.5)


def sim_faults(cli, bus, instance, stream, scenario, unit, address):
    """vdev's other fault hooks (imu_i2c/D-42): each fault is reported, then clears by itself.

    A short fault can come and go between two reads of the entries, so the
    checks compare counts; wait_recovered checks that nothing stays active."""
    def check(action, *expected):
        """Each expected (source, instance, code, name, exact): the count grows, by `exact` if given."""
        before = [diag_entry(cli, *e[:3])['count'] for e in expected]
        scenario(action)
        for (source, inst, code, name, exact), count in zip(expected, before, strict=True):
            wait_until(lambda source=source, inst=inst, code=code, exact=exact, count=count:
                       diag_entry(cli, source, inst, code)['count'] >= count + (exact or 1),
                       f'{name} after {action}', timeout=15)
        wait_recovered(cli, instance, stream, action, timeout=15)
        assert not diag_entry(cli, I2C, bus, BUS_FAULT)['state'] & ACTIVE, ('BusFault still active', action)
        for (source, inst, code, name, exact), count in zip(expected, before, strict=True):
            grown = diag_entry(cli, source, inst, code)['count'] - count
            assert exact is None or grown == exact, (name, action, grown)

    read_failed = (48, instance, READ_FAILED, 'ReadFailed', None)
    # A sensor that lost its setup still answers, with no new samples: a stall.
    # A reset between a fresh sample and a due readback shows as a mismatch
    # instead, which reinitializes without Stalled (imu_i2c/D-34). Every reset
    # must reinitialize and recover; repeat it until one is seen as a stall.
    stalls = diag_entry(cli, 48, instance, STALLED)['count']
    for resets in range(1, RESET_TRIES + 1):  # noqa: B007  (the PASS line below prints it)
        check(f'imu-reset {unit} {address:#x}', (48, instance, REINIT, 'Reinit', None))
        if diag_entry(cli, 48, instance, STALLED)['count'] > stalls:
            break
    else:
        raise AssertionError(f'no Stalled in {RESET_TRIES} sensor resets')
    check(f'i2c-fail {unit} {address:#x} nack 3', read_failed, (I2C, bus, TRANSFER_ABORTED, 'TransferAborted', 3))
    check(f'i2c-fail {unit} {address:#x} timeout 3', read_failed, (I2C, bus, TIMEOUTS, 'Timeouts', 3))
    check(f'i2c-hold {unit} on', read_failed, (I2C, bus, BUS_FAULT, 'BusFault', None),
          (I2C, bus, RECOVERIES, 'Recoveries', None))
    print(f'PASS simulated faults: a sensor reset (Stalled at reset {resets}), failed transfers '
          '(TransferAborted, Timeouts) and a held bus (BusFault) are reported and clear; samples valid again', flush=True)


def mpu6050_recovery(cli, instance, stream, sim=None):
    """Unplug and replug, by the operator or vdev's hooks: a fault, a counted reinit, then valid samples
    with the fault cleared."""
    def entry(code):
        return diag_entry(cli, 48, instance, code)
    reinits = entry(REINIT)['count']
    if sim is not None:
        next(sim)
    else:
        print('Recovery: unplug the MPU6050 breakout now and leave it out until asked to replug (up to 120 s).', flush=True)
    wait_until(lambda: not stream(['valid'])[0] and any(entry(c)['state'] & ACTIVE for c in (READ_FAILED, STALLED)),
               'ReadFailed or Stalled after the unplug', timeout=120, interval=.5)
    faults = [name for name, code in (('ReadFailed', READ_FAILED), ('Stalled', STALLED))
              if entry(code)['state'] & ACTIVE]
    if sim is not None:
        # An unplugged sensor NACKs; a stall needs a sensor that answers.
        assert faults == ['ReadFailed'], faults
        next(sim)
    else:
        print(f'Recovery: {" and ".join(faults)} active. Plug the breakout back in now (up to 120 s).', flush=True)
    wait_recovered(cli, instance, stream, 'the replug', timeout=120)
    counted = entry(REINIT)['count']
    assert counted > reinits, ('Reinit not counted', reinits, counted)
    print(f'PASS MPU6050 recovery: {" and ".join(faults)}, Reinit {reinits} -> {counted}, then cleared with '
          'valid samples again')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cli', required=True)
    parser.add_argument('--endpoint', required=True)
    parser.add_argument('--modules', choices=['real','sim'], required=True)
    parser.add_argument('--scenario-file', help="sim: vdev's --scenario-file, for the motion and the unplug")
    parser.add_argument('--missing-sensor', action='store_true')
    parser.add_argument('--sda', type=int, default=8)
    parser.add_argument('--scl', type=int, default=9)
    parser.add_argument('--unit', type=int, default=0, help='main MCU I2C unit serving SDA and SCL')
    parser.add_argument('--model', choices=sorted(DEFAULT_ADDRESS), default='bno055',
                        help='imu.i2c model; the default address follows it')
    parser.add_argument('--address', type=lambda s:int(s,0), default=None,
                        help='7-bit address (default 0x28 for bno055, 0x68 for mpu6050)')
    parser.add_argument('--recovery', action='store_true',
                        help='mpu6050: unplug and replug of the breakout, by the operator or (sim) by vdev, then vdev\'s other fault hooks')
    parser.add_argument('--stack-wait', type=float, default=0, help='hold the test layout for stack observation')
    parser.add_argument('--skip-calibration', action='store_true', help='real sensor: skip the 3/3/3/3 gate; the profile, reboot and mode checks still run')
    parser.add_argument('--calibration-wait', type=float, default=0, help='seconds allowed for physical calibration to reach 3/3/3/3 (real sensor only)')
    args = parser.parse_args()
    try:
        if any(not math.isfinite(v) or not 0 <= v <= 3600 for v in (args.stack_wait,args.calibration_wait)):
            parser.error('waits must be finite and between 0 and 3600 seconds')
        run(args.cli,args.endpoint,args.modules,args.missing_sensor,args.sda,args.scl,args.address,args.stack_wait,
            args.calibration_wait,args.skip_calibration,unit=args.unit,model=args.model,recovery=args.recovery,
            scenario=file_scenario(args.scenario_file) if args.scenario_file else None)
    except (AssertionError,RuntimeError) as exc:
        sys.exit(f'imu_smoke.py: {exc}')
