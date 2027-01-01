"""Offline tests of the fixture measurements (host/test/hil/_fixture_checks.py) on a simulated board and Pico."""
from __future__ import annotations

from contextlib import contextmanager, nullcontext
import struct
import sys
from types import SimpleNamespace

import pytest

from bench.fixture import (
    CapturedEdge,
    CaptureStartResult,
    CaptureStopResult,
    ChannelSummary,
    ClockReading,
    FixtureError,
)
from bench.boards import adapter
from bench.measured_fixture import protocol_client
from hil import _fixture_checks as checks

TICK_HZ = 30_000_000
TICKS_PER_US = TICK_HZ // 1_000_000
TIME_REQUEST, TIME_RESPONSE = 0x02, 0x42
MOTOR = ('fb', 'pwm', 'pid')


class Sim:
    """A board with one motor, one servo and one encoder, wired to a Pico; time moves only here."""

    def __init__(self, pwm_chan=0, dir_chan=1, servo_chan=2):
        self.now_us = 1_000_000
        self.chans = {'pwm': pwm_chan, 'dir': dir_chan, 'servo': servo_chan}
        # Faults, set by a test.
        self.duty_error, self.pulse_error_us = 0.0, 0.0
        self.quiet_us, self.disarm_us, self.watchdog_us = 400, 200, 100_000
        self.count_bits = 32
        self.params, self.labels, self.log = {}, [], []
        self.items, self.values, self.armed, self.reason = (), {}, False, 0
        self.command_us = 0
        self.segments = []          # [start, end, duty] of the streamed PWM
        self.count = 0
        self.frames = []
        self.client = self.proto = self.serial = self
        self.hello = SimpleNamespace(capture_tick_hz=TICK_HZ)
        self.pulses = None
        self.metrics = {}

    # the test's evidence
    def metric(self, key, value):
        self.metrics[key] = value

    # time
    def sleep(self, seconds):
        self.now_us += round(seconds * 1e6)

    def monotonic(self):
        self.now_us += 5
        return self.now_us / 1e6

    # the CLI
    def __call__(self, op, *args):
        self.log.append((op, *args))
        if op == 'add':
            self.labels.append((args[0], args[1]))
            return {'instance': len(self.labels)}
        if op == 'set':
            for arg in args:
                key, value = arg.split('=')
                self.params[tuple(int(part) for part in key.split(':'))] = value
        elif op == 'cmd-config':
            self.items = tuple(int(arg.split(':')[0]) for arg in args[2:])
        elif op == 'cmd-send':
            self.values = dict(zip(self.items, map(float, args[2:]), strict=True))
        elif op in ('arm', 'disarm'):
            self.armed = op == 'arm'
        elif op == 'sub-stream':
            return {'typed_values': [self.count]}
        return None

    def reboot(self):
        self.armed = False

    def param(self, type_, item, default=0.0):
        found = [v for (t, _, i), v in self.params.items() if (t, i) == (type_, item)]
        return float(found[-1]) if found else default

    # the protocol client
    def request(self, family, op, body=b'', **_kw):
        if (family, op) == (5, 4):
            return bytes((7, 0x10))
        if (family, op) == (1, 2):
            self.armed, self.reason = True, 0
        if (family, op) == (1, 3):
            self._end(self.now_us + self.disarm_us)
            self.armed = False
        self.now_us += 50
        return b''

    def send_command(self, kind, payload):
        if kind == TIME_REQUEST:
            ident, = struct.unpack_from('<H', payload, 1)
            self.frames.append((TIME_RESPONSE, struct.pack('<BHQQ', 1, ident, self.now_us, self.now_us)))
        else:
            assert kind == 0x10
            self._end(self.now_us)
            self.segments.append([self.now_us, None, struct.unpack('<f', payload[4:8])[0]])
            self.command_us = self.now_us

    def _end(self, end_us):
        if self.segments and self.segments[-1][1] is None:
            self.segments[-1][1] = end_us

    def read_frame(self, timeout):
        self.now_us += 20
        if self.frames:
            return self.frames.pop(0)
        if self.armed and self.segments and self.now_us >= self.command_us + self.watchdog_us:
            self.armed, self.reason = False, 2
        status = bytes((checks.CORE_PROTOCOL_VERSION, 0, 0, 0)) + self.now_us.to_bytes(8, 'little')
        return 0x80, status + bytes((int(self.armed), 0, 0, 0, 0, 0, self.reason))

    def reset_input(self):
        self.frames.clear()

    def close(self):
        self.log.append(('close',))

    # the Pico
    def get_clock(self):
        self.now_us += 20
        return ClockReading(self.now_us, 150_000_000, self.now_us / 1e6, 0.0)

    def poll_bulk(self, *, duration_s):
        self.sleep(duration_s)

    def capture_start(self, mask, *, stream_bulk):
        self.start_us, self.mask = self.now_us, mask
        return CaptureStartResult(mask, self.now_us, 0)

    def capture_stop(self):
        window_us = self.now_us - self.start_us
        channels = tuple(self._summary(name, chan, window_us)
                         for name, chan in sorted(self.chans.items(), key=lambda item: item[1])
                         if self.mask >> chan & 1)
        return CaptureStopResult(self.now_us, channels)

    def _summary(self, name, chan, window_us):
        def steady(level):
            return ChannelSummary(chan, level, level, 0, 0, 0, 0, 0, 0, 0, 0, 0)

        duty = self.values.get(checks.PID, 0.0) if self.armed else 0.0
        if name == 'dir':
            return steady(int(duty < 0))
        if name == 'pwm':
            hz, high_us = self.param(checks.PWM_DIR, 5), 0.0
            if duty:
                high_us = (abs(duty) + self.duty_error) * 1e6 / hz
        else:
            hz = self.param(checks.SERVO, 2)
            if self.armed:
                high_us = 1500 + 500 * self.values[checks.SERVO] + self.pulse_error_us
            else:
                high_us = 1500 if self.param(checks.SERVO, checks.SERVO_DISARM_MODE) == checks.HOLD_PARK else 0
        if not high_us:
            return steady(0)
        period, high = round(TICK_HZ / hz), round(high_us * TICKS_PER_US)
        pulses = int(window_us * hz / 1e6)
        return ChannelSummary(chan, 0, 0, 0, 2 * pulses, pulses - 1, period, period, (pulses - 1) * period,
                              high, high, pulses * high)

    def drain_edges(self, chan):
        """The streamed PWM or DIR edges: whole 100 us pulses at 5 kHz, DIR after `quiet_us` of low PWM."""
        pwm, dir_, reverse = [], [], False
        for start, end, duty in self.segments:
            if end is None:
                end = start + self.watchdog_us
            if (duty < 0) != reverse:
                reverse = duty < 0
                dir_.append((start + self.quiet_us, int(reverse)))
                start += self.quiet_us + 50
            for rise in range(start + 1, end - 100, 200):
                pwm += [(rise, 1), (rise + 100, 0)]
        edges = pwm if chan == self.chans['pwm'] else dir_
        return [CapturedEdge(chan, level, (us - self.start_us) * TICKS_PER_US) for us, level in edges]

    def gpio_config(self, pin, mode, *, initial_level=0):
        self.log.append(('gpio', pin, mode))

    def gpio_read(self, mask):
        return SimpleNamespace(levels_mask=0)

    def quad_start(self, edge_hz, *, dir, edge_count, target_id, glitch_every_n=0, **_glitch):
        moved = dir * edge_count * (-1 if self.params.get((checks.QUAD, 1, 7)) == 'true' else 1)
        half = 1 << (self.count_bits - 1)
        self.count = (self.count + moved + half) % (2 * half) - half
        self.pulses = SimpleNamespace(edges_emitted=edge_count, tx_underrun_count=0, active=False,
                                      glitches_emitted=edge_count // glitch_every_n if glitch_every_n else 0)

    def quad_status(self):
        return self.pulses

    quad_stop = quad_status

    def quad_glitch(self, _mask, _width_ns, _gap_ns, count, *, target_id):
        return SimpleNamespace(emitted=count, tx_underrun_count=0)


@pytest.fixture(params=['s3', 'h723'])
def rig(request, monkeypatch):
    """(simulated board and Pico, its `Board`), with either board's channels."""
    sim = Sim() if request.param == 's3' else Sim(4, 5, 6)
    monkeypatch.setattr(checks, 'time', SimpleNamespace(sleep=sim.sleep, monotonic=sim.monotonic))
    monkeypatch.setattr(checks, 'preflight', lambda _device: (None, SimpleNamespace()))
    monkeypatch.setattr(checks, 'preserve_layout', lambda *_args, **_kw: nullcontext())
    # The real module needs pyserial.
    monkeypatch.setitem(sys.modules, 'smoke_protocol_firmware',
                        SimpleNamespace(TIME_REQUEST=TIME_REQUEST, TIME_RESPONSE=TIME_RESPONSE))
    board = checks.Board(open_client=lambda: sim, pwm_chan=sim.chans['pwm'], dir_chan=sim.chans['dir'],
                         servo_chan=sim.chans['servo'], pwm_pins=(39, 40), servo_pin=16, servo_units=('14=0',),
                         cadence_hz=checks.SAFETY_PWM_HZ if request.param == 'h723' else None)
    return sim, board


def pwm_sweep(sim, board):
    return checks.measure_pwm_sweep(sim, sim, board, MOTOR, tol_duty=lambda _freq: 0.01)


def watchdog(sim, board):
    return checks.measure_watchdog(sim, sim, board, MOTOR, sim, clock_after=lambda _client: sim.get_clock())


def test_pwm_sweep(rig):
    sim, board = rig
    rows = pwm_sweep(sim, board)
    assert [(row['freq_hz'], row['duty']) for row in rows] == [
        (freq, duty) for freq in (5000, 20000, 100000) for duty in (0.25, 0.50, 0.75, -0.50)]
    assert sim.labels == [(checks.MOCK_FB, 'fb'), (checks.PWM_DIR, 'pwm'), (checks.PID, 'pid')]
    assert not sim.armed and sim.log[-1] == ('cmd-clear', 0)


def test_pwm_sweep_fails_on_a_wrong_duty_and_disarms(rig):
    sim, board = rig
    sim.duty_error = 0.02
    with pytest.raises(AssertionError):
        pwm_sweep(sim, board)
    assert sim.log[-2:] == [('disarm',), ('cmd-clear', 0)]


def test_servo_sweep(rig):
    sim, board = rig
    rows = checks.measure_servo_sweep(sim, sim, board, 'servo')
    assert [(row['freq_hz'], row['target_us']) for row in rows] == [
        (freq, us) for freq in (50, 100, 333) for us in (1000.0, 1500.0, 2000.0)]
    sim.pulse_error_us = 4.0
    with pytest.raises(AssertionError):
        checks.measure_servo_sweep(sim, sim, board, 'servo')


def test_reversal(rig):
    sim, board = rig
    checks.measure_reversal(sim, sim, board, MOTOR, sim)
    result = sim.metrics['reversal']
    assert result['dir_transitions'] == 3 and result['min_quiet_before_dir_s'] >= 1 / checks.SAFETY_PWM_HZ
    assert ('close',) in sim.log


def test_reversal_fails_without_the_quiet_period(rig):
    sim, board = rig
    sim.quiet_us = 50
    with pytest.raises(FixtureError, match='quiet gap'):
        checks.measure_reversal(sim, sim, board, MOTOR, sim)


def test_disarm_latency(rig):
    sim, board = rig
    checks.measure_disarm_latency(sim, sim, board, MOTOR, sim)
    assert 0.0 <= sim.metrics['disarm_latency_s'] < 0.001


@pytest.mark.parametrize(('metric', 'measure'), [
    ('reversal', lambda sim, board: checks.measure_reversal(sim, sim, board, MOTOR, sim)),
    ('disarm_latency_s', lambda sim, board: checks.measure_disarm_latency(sim, sim, board, MOTOR, sim)),
    ('watchdog_active_s', watchdog),
])
def test_a_measurement_is_kept_when_the_layout_restore_fails(rig, monkeypatch, metric, measure):
    @contextmanager
    def failing_restore(*_args, **_kw):
        yield
        raise RuntimeError('restore failed')

    sim, board = rig
    monkeypatch.setattr(checks, 'preserve_layout', failing_restore)
    with pytest.raises(RuntimeError, match='restore failed'):
        measure(sim, board)
    assert set(sim.metrics) == {metric}


def test_disarm_latency_fails_when_late(rig):
    sim, board = rig
    sim.disarm_us = 20_000
    with pytest.raises(FixtureError, match='latency'):
        checks.measure_disarm_latency(sim, sim, board, MOTOR, sim)
    assert ('close',) in sim.log


def test_watchdog(rig):
    sim, board = rig
    run = watchdog(sim, board)
    assert 0.098 <= run.active_s <= 0.101
    assert run.stimulus.earliest < run.stimulus.latest < run.edges[-1].tick64


def test_watchdog_reports_pwm_after_the_limit(rig):
    sim, board = rig
    sim.watchdog_us = 130_000
    # Still pulsing at the 115 ms limit, where the active window ends.
    with pytest.raises(FixtureError, match='lacks a complete active PWM interval'):
        watchdog(sim, board)


def test_encoder(rig):
    sim, _ = rig
    encoder = checks.EncoderRig(sim, sim, (9, 10))
    encoder.add('enc', 17, 18, unit=0)
    assert encoder.check_counting() == {'pos_70k': 70_000, 'neg_70k': -70_000, 'pos_500k_100k': 100_000,
                                        'invert_4k': -4_000}
    encoder.set_filter(1000)
    assert encoder.run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1) == 2_000
    burst, moved = encoder.burst()
    assert burst.emitted == 200 and moved == 0


def test_encoder_fails_without_the_16_bit_extension(rig):
    sim, _ = rig
    sim.count_bits = 16
    encoder = checks.EncoderRig(sim, sim, (9, 10))
    encoder.add('enc', 17, 18, unit=0)
    with pytest.raises(AssertionError, match='pos_70k'):
        encoder.check_counting()


def test_cross_clock_signals(rig):
    sim, board = rig
    with checks.cross_clock_signals(sim, sim, board, (*MOTOR, 'servo')) as metrics:
        assert metrics == {'pwm_hz': pytest.approx(25_000), 'servo_hz': pytest.approx(50),
                           'servo_us': pytest.approx(1500)}
    sim.pulse_error_us = 2.0
    with pytest.raises(AssertionError):
        with checks.cross_clock_signals(sim, sim, board, (*MOTOR, 'servo')):
            pass


@pytest.mark.parametrize('spent, remaining', [(0, 60.5), (20, 40.5), (61, 0)])
def test_cross_clock_wait_counts_elapsed_time(monkeypatch, spent, remaining):
    waits = []
    monkeypatch.setattr(checks.time, 'monotonic', lambda: 100 + spent)
    monkeypatch.setattr(checks.time, 'sleep', waits.append)
    checks.wait_for_clock_window(ClockReading(100_000_000, 150_000_000, 100, 0))
    assert waits == ([remaining] if remaining else [])


@pytest.mark.parametrize('first_ping_s', [0.0, 0.55])
def test_target_clock_starts_after_reboot_before_capture(rig, monkeypatch, first_ping_s):
    sim, board = rig
    moments = []
    reboot = sim.reboot
    capture = sim.capture_start

    def record_reboot():
        moments.append(('reboot', sim.monotonic()))
        return reboot()

    def record_capture(*args, **kwargs):
        moments.append(('capture', sim.monotonic()))
        return capture(*args, **kwargs)

    def sample(_board, _fix, ident):
        before_s = sim.monotonic()
        moments.append(('sample', before_s))
        if ident == 0x4300:
            sim.sleep(first_ping_s)
        after_s = sim.monotonic()
        before = ClockReading(round(before_s * 1e6), 150_000_000, before_s, 0)
        after = ClockReading(round(after_s * 1e6), 150_000_000, after_s, 0)
        target = round((before_s + after_s) * 0.5e6)
        return (before.uptime_us, target, after.uptime_us), before, after

    sim.reboot = record_reboot
    sim.capture_start = record_capture
    monkeypatch.setattr(checks, 'sample_target_clock', sample)
    metrics = checks.measure_cross_clock(sim, sim, board, (*MOTOR, 'servo'), compare_target=True)
    assert [kind for kind, _ in moments] == ['reboot', 'sample', 'capture', 'sample']
    assert moments[3][1] - moments[1][1] == pytest.approx(60.5 + first_ping_s)
    assert metrics['h723_clock']['dt_fixture_min_s'] == pytest.approx(60.5)


def test_status_times_out(rig):
    sim, _ = rig
    sim.read_frame = lambda timeout: (sim.sleep(timeout), (0, b''))[1]
    with pytest.raises(TimeoutError):
        checks.device_status(sim)


def test_protocol_client_connects(monkeypatch):
    from hil.tests.raw_board import Board, Clock, Port, PortGone

    clock = Clock()
    s3 = adapter('esp32s3').identity
    board = Board(clock, s3)
    port = Port(board, 'COM7', 921600)
    monkeypatch.setitem(sys.modules, 'serial', SimpleNamespace(Serial=Port, SerialException=PortGone))
    client = protocol_client(port)
    info = client.connect()
    assert info['image'] == s3.image
    assert info['device_id'] == board.device_id.hex()
