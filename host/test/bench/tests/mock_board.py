"""A made-up main board with the mock modules, as the CLI shows it, on a virtual clock.

Enough of the core for the whole body of each shared smoke: layout, SAVE and REBOOT, arming, command and
subscription groups, capture, the test generator and BenchStall. `MockBoard(kind)` has the identity of an
adapter. A board whose port doesn't stay has no endpoint before its first command, and another one after
each reboot, like a `CdcDevice`.
"""
from __future__ import annotations

from collections import deque
import json
import math
from pathlib import Path
from subprocess import CompletedProcess

from bench.boards import adapter
from bench.cli import CliError
from bench.endpoints import LINK_BAUD_RATES
from identity_smoke import CORE_PROTOCOL_VERSION

LOOP, ACTUATOR, FEEDBACK, FUSION, PID, I2C, IMU = 5, 112, 113, 115, 0x20, 0x41, 0x30
TICKS, OVERRUNS, LAST_RUN, MAX_RUN = 256, 257, 258, 259
BAD_VALUE, CAPACITY, WRONG_STATE = 1, 30, 46
CAPACITIES = {'esp32s3': 1 << 20, 'h723': 1 << 16}
ELF = 'ab' * 32
GAIN, TAU_S, DEADBAND = 10.0, 0.1, 0.02  # actuator.mock's defaults


class Clock:
    """Stands in for the `time` module."""

    def __init__(self):
        self.now = 1000.0

    def monotonic(self):
        return self.now

    time = monotonic

    def sleep(self, seconds):
        self.now += max(0, seconds)


class Refused(Exception):
    """A refusal on its way to `code`, with its envelope."""

    def __init__(self, detail=0, result=1, code=5):
        self.envelope, self.code = dict(ok=False, result=result, detail=detail), code


def parsed(text):
    if not isinstance(text, str):
        return text
    if text in ('true', 'false'):
        return text == 'true'
    try:
        return int(text, 0)
    except ValueError:
        return float(text) if text[0] in '-.0123456789' else text


class MockBoard:
    cli_path = Path('drivelink-cli')
    CALL_S = 0.05  # what a CLI process takes
    BOOT_S = 0.8
    MONITOR_S = 0.065  # what the safety monitor allows a loop to miss
    IMU_ITEMS = ('yaw', 'quaternion.w', 'valid', 'sample_age_us', 'calibration_write', 'mpu6050.gyro_range',
                 'mpu6050.accel_range', 'mpu6050.dlpf', 'mpu6050.sample_rate_div', 'mpu6050.gyro_bias_z')
    CORES = dict(core_0=0, core_1=1, any=2)
    TASKS = ('main', 'link_rx', 'link_tx', 'diag', 'timer', 'core_cfg')

    def __init__(self, kind='esp32s3', clock=None, *, capacity=None, bench=False, faults=True, free=None):
        self.board = adapter(kind)
        self.clock = clock or Clock()
        self.capacity = capacity or CAPACITIES[kind]
        self.bench, self.faults, self.free = bench, faults, free or {}
        self.usb = not self.board.keeps_port
        self.endpoint = None if self.usb else 'serial://COM7'
        self.port = 7
        self.commands = []
        self.asked = []  # what each capture was configured with
        self.late = set()  # ticks from a start of the test generator to the trigger that it gave
        self.tick_us, self.stage, self.away = 80, 2, False
        self.late_start_us = 0  # how late the tick after the start of the test generator is
        self.saved = {(LOOP, 0): ('control', 255), (LOOP, 1): ('sensor', 255)}
        self.saved_values = {(LOOP, 0, 1): 1000, (LOOP, 1, 1): 100, (LOOP, 0, 2): True, (LOOP, 1, 2): False,
                             (LOOP, 0, 3): 0, (LOOP, 1, 3): 0, (0, 0, 3): 0, (0, 0, 4): 200, (0, 0, 16): 16, (0, 0, 22): 16, (0, 0, 48): 3}
        self.saved_name = 'bench'
        self.boot()

    # -- boots -----------------------------------------------------------------------------------

    def boot(self):
        self.booted = self.clock.now
        self.pending, self.running = dict(self.saved), dict(self.saved)
        self.pending_values, self.values = dict(self.saved_values), dict(self.saved_values)
        self.name, self.dirty = self.saved_name, False
        self.arm, self.reason = 0, 0
        self.watchdog_from = self.clock.now
        self.subs, self.group = {}, None
        self.inputs, self.accepted, self.plant, self.integral = {}, {}, {}, {}
        self.request = {}  # an actuator's duty of the tick before
        self.loops = {i: dict(ticks=0, overruns=0, at=self.clock.now) for t, i in self.running if t == LOOP}
        self.stalled = None
        self.capture = dict(state='idle', configured=False, recorded=0, trigger_index=None, irregular=False)
        self.testgen = dict(state='idle', reason='none')

    def restore_target(self):
        return ['--endpoint', str(self.endpoint)]

    # -- time ------------------------------------------------------------------------------------

    def value(self, type_, instance, item, default=0):
        return self.values.get((type_, instance, item), default)

    def rate(self, loop):
        return self.values.get((LOOP, loop, 1), 100)

    def advance(self):
        """Run every loop up to now."""
        now = self.clock.now
        while True:
            due = [(state['at'] + 1 / self.rate(loop), loop) for loop, state in self.loops.items()]
            at, loop = min(due, default=(now + 1, None))
            if at > now:
                break
            self.monitor(at)
            state = self.loops[loop]
            if self.stalled and self.stalled[0] == loop and self.stalled[1] <= at < self.stalled[2]:
                end = self.stalled[2]
                if end > now:
                    break
                self.monitor(end)  # it runs during the stall, or right after it on one core
                state['overruns'] += round((end - state['at']) * self.rate(loop)) - 1
                state['at'], self.stalled = end, None
                continue
            state['at'] = at
            state['ticks'] += 1
            if loop == 0:
                self.tick(1 / self.rate(0))
        self.monitor(now)

    def monitor(self, at):
        if self.arm != 1:
            return
        if self.stalled and self.stalled[0] == 0 and at >= self.stalled[1] + self.MONITOR_S:
            self.disarm(4, 2)
        elif at - self.watchdog_from >= self.value(0, 0, 4, 200) / 1000 and self.stalled is None:
            self.disarm(2)

    def disarm(self, reason, state=0):
        self.arm, self.reason = state, reason
        self.accepted.clear()
        self.inputs.clear()
        if self.testgen['state'] == 'running':
            self.testgen.update(state='idle', reason='disarmed')

    def tick(self, dt):
        self.generate()
        for (type_, instance) in self.running:
            if type_ == PID:
                self.control(instance, dt)
        for (type_, instance) in self.running:
            if type_ == ACTUATOR:
                plant = self.plant.setdefault(instance, dict(v=0.0, p=0.0, duty=0.0))
                asked = plant.get('from_pid', self.inputs.get((ACTUATOR, instance, 512), 0.0)) if self.arm == 1 else 0.0
                plant['duty'], self.request[instance] = self.request.get(instance, 0.0), asked
                if self.arm != 1 or abs(plant['duty']) < DEADBAND:
                    plant['duty'] = 0.0
                plant['v'] += (GAIN * plant['duty'] - plant['v']) * (1 - math.exp(-dt / TAU_S))
                plant['p'] += plant['v'] * dt
        self.record()

    def control(self, instance, dt):
        """controller.cascade_pid: 0 open loop, 1 velocity, 2 position."""
        def param(item, default):
            return self.value(PID, instance, item, default)

        plant = self.plant.setdefault(param(1, 0) & 255, dict(v=0.0, p=0.0, duty=0.0))
        mode, cap = param(16, 0), param(17, 1.0)
        item = {0: 514, 1: 512, 2: 513}[mode]
        fresh = self.arm == 1 and self.accepted.get((PID, instance, item)) == mode
        target = self.inputs.get((PID, instance, item), 0.0) if fresh else 0.0
        wanted, duty = 0.0, 0.0
        if fresh and mode == 0:
            duty = target
        elif fresh:
            limit = param(18, 4.0)
            wanted = target if mode == 1 else max(-limit, min(limit, param(48, 1.5) * (target - plant['p'])))
            error = wanted - plant['v']
            total = self.integral.get(instance, 0.0) + param(33, .3) * error * dt
            self.integral[instance] = max(-cap, min(cap, total))
            duty = param(32, .02) * error + self.integral[instance]
        if not fresh:
            self.integral[instance] = 0.0
        plant['from_pid'] = max(-cap, min(cap, duty))
        self.signals = {**getattr(self, 'signals', {}), (PID, instance): (plant['p'], plant['v'], plant['from_pid'],
                                                                         wanted, not fresh)}

    def signal(self, ref):
        type_, instance, item = ref
        if type_ == LOOP:
            state = self.loops[instance]
            return {TICKS: state['ticks'], OVERRUNS: state['overruns'], LAST_RUN: self.tick_us, MAX_RUN: self.tick_us}[item]
        if item >= 512:
            return self.inputs.get(ref, 0.0)
        if type_ == ACTUATOR:
            plant = self.plant.get(instance, dict(v=0.0, p=0.0, duty=0.0))
            return {256: plant['v'], 257: plant['p'], 258: plant['duty']}[item]
        if type_ == PID:
            return getattr(self, 'signals', {}).get((PID, instance), (0.0, 0.0, 0.0, 0.0, True))[item - 256]
        return 0.0

    # -- capture and test generator ----------------------------------------------------------------

    def generate(self):
        run = self.testgen
        if run['state'] != 'running':
            return
        t = (self.loops[0]['ticks'] - run['from']) / self.rate(0)
        if self.loops[0]['ticks'] - run['from'] == 1:
            t += self.late_start_us * 1e-6
        if run['duration'] and t >= run['duration']:
            run.update(state='idle', reason='completed')
            self.write(run['target'], 0.0)
            return
        sweep = (run['f1'] - run['f0']) * t * t / (2 * (run['duration'] or 1))
        self.write(run['target'], run['amplitude'] * (
            1 if run['waveform'] == 'step' else math.sin(2 * math.pi * (run['f0'] * t + sweep))))

    def write(self, ref, value):
        self.inputs[ref] = value
        self.accepted[ref] = self.value(PID, ref[1], 16, 0) if ref[0] == PID else 0

    def record(self):
        """`CaptureService::record()`: triggers count at recorded ticks only."""
        capture = self.capture
        if capture['state'] not in ('armed', 'triggered'):
            return
        capture['phase'] += 1
        if capture['phase'] < capture['divider']:
            return
        capture['phase'] = 0
        capture['rows'].append([self.signal(ref) for ref in capture['refs']])
        capture['total'] += 1
        capture['recorded'] = len(capture['rows'])
        if capture['state'] == 'armed':
            level = self.inputs.get(capture['watch'], 0.0)
            fire = capture['forced'] or capture['before'] < capture['level'] <= level
            capture['before'] = level
            if fire:
                if capture['kind'] == 'testgen_start':
                    self.late.add(self.loops[0]['ticks'] - self.testgen['from'])
                capture.update(state='triggered', left=capture['samples'] - capture['pre'],
                               trigger_index=min(capture['total'] - 1, capture['pre']))
        if capture['state'] == 'triggered':
            capture['left'] -= 1
            if not capture['left']:
                capture['state'] = 'done'

    def do_capture_status(self):
        return dict(self.capture)

    def do_capture_config(self, loop, divider, samples, pre, trigger, *rest):
        if self.capture['state'] in ('armed', 'triggered'):
            raise Refused(WRONG_STATE, 7)
        watch, level = None, 0.0
        if trigger == 'threshold':
            watch, _, level, *rest = rest
        refs = [self.ref(ref) for ref in rest]
        assert len(refs) <= 16 and divider >= 1 and pre < samples and loop == 0, (divider, samples, pre, rest)
        self.asked.append((trigger, divider, samples, pre, len(refs)))
        if samples * len(refs) * 4 > self.capacity:
            raise Refused(CAPACITY)
        self.capture = dict(state='idle', configured=True, recorded=0, trigger_index=None, irregular=False, divider=divider,
                            samples=samples, pre=pre, kind=trigger, refs=refs, watch=watch and self.ref(watch), level=level,
                            period_us=round(1e6 / self.rate(0)), sample_period_us=round(1e6 * divider / self.rate(0)))
        return {}

    def do_capture_arm(self):
        if not self.capture['configured'] or self.capture['state'] in ('armed', 'triggered'):
            raise Refused(WRONG_STATE, 7)
        self.capture.update(state='armed', rows=deque(maxlen=self.capture['samples']), total=0, recorded=0,
                            trigger_index=None, forced=False, phase=self.capture['divider'] - 1, before=0.0)
        return {}

    def do_capture_trigger(self):
        if self.capture['state'] != 'armed':
            raise Refused(WRONG_STATE, 7)
        self.capture['forced'] = True
        return {}

    def do_capture_abort(self):
        if self.capture['state'] != 'idle':
            self.capture.update(state='idle', recorded=0)
        return {}

    def do_capture_wait(self, timeout_ms):
        end = self.clock.now + timeout_ms / 1000
        while self.capture['state'] != 'done':
            assert self.clock.now < end, 'the capture did not end'
            self.clock.sleep(.05)
            self.advance()
        found = {key: value for key, value in self.capture.items() if key != 'rows'}
        return dict(status=found, event=dict(name='capture_done', recorded=found['recorded'],
                                             trigger_index=found['trigger_index']))

    def do_capture_read(self):
        if self.capture['state'] != 'done':
            raise Refused(code=2)
        return dict(rows=[dict(typed_values=row) for row in self.capture['rows']])

    def do_testgen_status(self, _group):
        return dict(self.testgen)

    def do_testgen_stop(self, _group):
        if self.testgen['state'] == 'running':
            self.testgen.update(state='idle', reason='stopped')
        return {}

    def do_testgen_wait(self, _group, timeout_ms):
        if self.testgen.get('reason') == 'none':
            raise Refused(code=2)
        self.clock.sleep(timeout_ms / 1000)
        self.advance()
        return dict(status=dict(self.testgen))

    def do_testgen_start(self, _group, target, waveform, _offset, amplitude, f0, f1, duration_ms, _zero):
        if waveform not in ('step', 'chirp_linear', 'chirp_log') or 'nan' in map(str, (_offset, amplitude)):
            raise Refused(code=2)
        if self.arm != 1:
            raise Refused(8, 7)
        self.testgen = dict(state='running', reason='none', target=self.ref(target), waveform=waveform, amplitude=amplitude,
                            f0=f0, f1=f1, duration=duration_ms / 1000, **{'from': self.loops[0]['ticks'] + 1})
        if self.capture['state'] == 'armed' and self.capture['kind'] == 'testgen_start':
            self.capture['forced'] = True
        return {}

    def do_testgen_run(self, _group, period_ms, timeout_ms, *args):
        self.do_arm()
        self.do_testgen_start(*args)
        self.feed(lambda: self.testgen['state'] != 'running', timeout_ms / 1000, period_ms / 1000)
        self.disarm(1)
        return dict(status=dict(self.testgen), interrupted=False)

    # -- arming and commands -----------------------------------------------------------------------

    def feed(self, done, timeout, period=.02):
        """Keep the watchdog fed until `done()`, as a running CLI command does."""
        end = self.clock.now + timeout
        while self.clock.now < end and not done():
            self.watchdog_from = self.clock.now
            self.clock.sleep(period)
            self.advance()

    def do_arm(self):
        if self.arm == 2:
            raise Refused(39, 9)
        if any(type_ == IMU for type_, _ in self.running):
            raise Refused(32, 9)
        self.arm, self.watchdog_from = 1, self.clock.now
        self.accepted.clear()
        return {}

    def do_disarm(self):
        if self.arm == 1:
            self.disarm(1)
        return {}

    def do_ack_fault(self):
        self.arm = 0
        return {}

    def do_cmd_config(self, _group, _loop, *refs):
        self.group = [self.ref(ref) for ref in refs]
        return {}

    def do_cmd_clear(self, _group):
        self.group = None
        return {}

    def do_cmd_send(self, _group, _counter, *values):
        self.watchdog_from = self.clock.now
        for ref, value in zip(self.group, values, strict=False):
            if self.arm == 1 and self.testgen.get('target') != ref or self.testgen['state'] != 'running':
                self.write(ref, value)
        return {}

    def do_cmd_run(self, _group, period_ms, count, *values):
        self.do_arm()
        for ref, value in zip(self.group, values, strict=True):
            self.write(ref, value)
        self.feed(lambda: False, count * period_ms / 1000, period_ms / 1000)
        self.disarm(1)
        return {}

    def do_sub_config(self, group, loop, divider, *refs):
        self.subs[group] = (loop, divider, [self.ref(ref) for ref in refs])
        return {}

    def do_sub_enable(self, _group, _on):
        return {}

    def do_sub_clear(self, group):
        self.subs.pop(group, None)
        return {}

    def do_sub_stream(self, group):
        loop, divider, refs = self.subs[group]
        self.clock.sleep(divider / self.rate(loop))
        self.advance()
        return dict(typed_values=[self.signal(ref) for ref in refs], timestamp_us=round(self.clock.now * 1e6))

    def do_groups(self):
        rows = [dict(id=group, kind='subscription', configured=True) for group in self.subs]
        return dict(groups=rows + [dict(id=0, kind='command', configured=self.group is not None)])

    def do_bench_stall(self, loop, ms):
        if not self.bench:
            raise Refused(9)
        if self.faults:
            self.stalled = loop, self.clock.now, self.clock.now + ms / 1000
        return {}

    def do_bench_crash(self):
        raise Refused(9)

    def do_status(self):
        overruns = [dict(loop_id=loop, overruns=state['overruns']) for loop, state in self.loops.items()]
        return dict(msg_type=128, flags=8 if self.dirty else 0, arm_state=self.arm, last_disarm_reason=self.reason,
                    overruns=overruns, timestamp_us=round(self.clock.now * 1e6))

    # -- identity, layout and settings -------------------------------------------------------------

    @staticmethod
    def ref(text):
        return tuple(int(part, 0) for part in str(text).split(':'))

    def do_info(self):
        found = self.board.identity
        loops = [dict(id=i, name=self.running[LOOP, i][0], rate_hz=self.rate(i), realtime=self.value(LOOP, i, 2, False))
                 for i in self.loops]
        return dict(device_id='0123456789ab', name=self.name, firmware_version='0.9', protocol_version=CORE_PROTOCOL_VERSION,
                    flags=0 if self.pending == self.running and self.pending_values == self.values else 1, loops=loops,
                    capture_capacity=self.capacity, mcu_kind=found.mcu, core_count=found.cores, board_id=found.board,
                    image=found.image)

    def do_types(self):
        return [dict(type=type_, name=str(type_)) for type_ in (0, LOOP, PID, ACTUATOR, FEEDBACK, FUSION, I2C, IMU)]

    def do_enums(self, _type, _item):
        return [dict(name=name, value=value) for name, value in self.CORES.items()]

    def do_items(self, type_):
        if int(type_) == LOOP:
            return [dict(id=3, name='core', value_type=6, default_bits=2, flags=1)]
        names = {I2C: ('sda', 'scl', 'unit'), IMU: ('bus', 'address', 'model', *self.IMU_ITEMS)}.get(int(type_))
        return ([dict(id=number, name=name) for number, name in enumerate(names, 1)] if names
                else [dict(id=260, name='waiting_for_command', value_type=0)])

    def do_codes(self):
        return [dict(source=0, code=1)]

    def do_diag_info(self):
        return dict(uptime_us=round((self.clock.now - self.booted) * 1e6))

    def do_diag_entries(self):
        return [dict(source=IMU, instance=i, code=1, state=1) for type_, i in self.running if type_ == IMU]

    def do_task_stats(self):
        names = [*self.TASKS, *(('usb_service', 'watchdog') if self.usb else ()), *(f'core_loop_{i}' for i in self.loops)]
        rows = []
        for name in names:
            loop = name.startswith('core_loop_') and self.board.identity.cores > 1
            core = self.value(LOOP, int(name[-1]), 3) if loop else 2
            asked = -1 if core == 2 else core
            rows.append(dict(name=name, free_bytes=self.free.get(name, 2048), requested=asked, initial_cpu=0, cpu=0,
                             initial=asked if self.bench else -2, effective=0 if loop else -1))
        return rows

    def do_heap_stats(self):
        return dict(free=1)

    def do_name(self, *new):
        if new:
            if len(new[0].encode()) > 16 or '\n' in new[0]:
                raise Refused(code=2)
            self.name, self.dirty = new[0], True
        return dict(name=self.name)

    def do_instances(self, *pending):
        rows = self.pending if pending else self.running
        return [dict(type=t, instance=i, label=label, loop=loop, state=int(t == IMU)) for (t, i), (label, loop) in rows.items()]

    def do_add(self, type_, label, loop=0):
        type_ = int(type_)
        instance = next(i for i in range(32) if (type_, i) not in self.pending)
        self.pending[type_, instance] = (label, 255 if type_ == LOOP else loop)
        if type_ == LOOP:
            self.pending_values.update({(LOOP, instance, 1): 100, (LOOP, instance, 2): False, (LOOP, instance, 3): 2,
                                        (LOOP, instance, 4): 5})
        return dict(instance=instance)

    def do_remove(self, type_, instance):
        key = int(type_), int(instance)
        del self.pending[key]
        self.pending_values = {ref: value for ref, value in self.pending_values.items() if ref[:2] != key}
        return {}

    def do_get(self, *refs):
        found = [self.values.get(self.ref(ref), 0) for ref in refs]
        return dict(values=found, typed_values=found)

    def do_get_pending(self, *refs):
        return dict(typed_values=[self.pending_values.get(self.ref(ref), 0) for ref in refs])

    def do_set(self, *items):
        reboot, values = False, []
        for item in items:
            text, _, value = item.partition('=')
            ref, value = self.ref(text), parsed(self.CORES.get(value, value))
            if ref[0] == LOOP and ref[2] == 3:
                if value not in (0, 1, 2):
                    raise Refused(code=2)
                if value == 1 and self.board.identity.cores == 1:
                    raise Refused(BAD_VALUE)
            values.append(value)
            self.pending_values[ref] = value
            if ref[:2] in self.running and not (ref[0] == LOOP and ref[2] != 1) and ref[0] != FEEDBACK or ref[0] == 0:
                self.values[ref], self.dirty = value, True
                if ref[0] == PID and ref[2] == 16:
                    self.accepted.clear()
            else:
                reboot = True
        return dict(typed_values=values, pending_reboot=reboot)

    def do_revert(self):
        self.name, self.values, self.dirty = self.saved_name, dict(self.saved_values), False
        return {}

    def do_discard(self):
        self.pending, self.pending_values = dict(self.running), dict(self.values)
        return {}

    def do_save(self):
        assert self.arm != 1, 'SAVE while armed'
        self.saved, self.saved_values, self.saved_name = dict(self.pending), dict(self.pending_values), self.name
        self.dirty = False
        return {}

    def do_reboot(self):
        self.clock.sleep(self.BOOT_S)
        self.port += 1
        self.away = self.usb
        self.boot()
        return {}

    def do_action(self, ref, *args):
        type_, instance, item = self.ref(ref)
        if (type_, item) == (ACTUATOR, 769):
            self.plant.pop(instance, None)
        blob = args[args.index('--blob') + 1] if '--blob' in args else ''
        return dict(typed_values=[0.0, 0.0], blob_hex=blob)

    def do_ota_status(self):
        return dict(elf_sha256=ELF, running_slot=0, boot_slot=0, state=0, pending_confirm=False)

    # -- the CLI -----------------------------------------------------------------------------------

    def __call__(self, op, *args, code=0, timeout=None):
        self.commands.append((op, *args))
        if self.usb:
            self.endpoint = f'serial://COM{self.port}'
        self.clock.sleep(self.CALL_S)
        if self.board.identity.cores == 1 and self.stalled and self.stalled[2] > self.clock.now:
            self.clock.now = self.stalled[2]  # the busy loop holds the only core: nothing answers
        self.advance()
        try:
            result, found = getattr(self, 'do_' + op.replace('-', '_'))(*args), 0
        except Refused as refusal:
            result, found = refusal.envelope, refusal.code
        if found != code:
            raise CliError((op, *args), found, result, '', 'unexpected CLI result')
        return result

    def _run(self, command, timeout, *, baud=None):
        """`events` right after a REBOOT: a USB port isn't back at the first try."""
        del baud
        op, count = command
        assert op == 'events' and count <= timeout, command
        self.clock.sleep(self.CALL_S)
        if self.away:
            self.away = False
            raise CliError(command, 3, None, '', 'port not found')
        self.endpoint = f'serial://COM{self.port}' if self.usb else self.endpoint
        records = [dict(data=dict(kind=1, source=IMU, instance=i, code=1, arg0=self.stage))
                   for type_, i in self.running if type_ == IMU]
        return CompletedProcess(command, 0, '\n'.join(map(json.dumps, records)), '')

    def refused(self, op, *args):
        try:
            self(op, *args)
        except CliError as error:
            return error.exit_code == 5
        return False

    def connect(self, timeout=20, probe='info'):
        return self(probe)

    def reboot(self, save=True, *, probe='info', timeout=20):
        if save:
            self('save')
        self('reboot')
        return self.connect(timeout, probe)

    def link_baud(self):
        return LINK_BAUD_RATES[self('get', '0:0:48')['typed_values'][0]]

    def frames(self, command, count, *, baud=None):
        found = []
        for _ in range(count):
            found.append(self(command))
        return found
