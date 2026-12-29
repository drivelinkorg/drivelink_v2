"""The measurements both boards make with the RP2350 fixture (test_fixture.py and test_h723_fixture.py).

Each test file describes its board once, as a `Board`: the pins and timer units it sets, the Pico
capture channels its signals are on and how it opens the protocol port. The test cases keep their
own markers, tolerances and verdicts where the boards differ.
"""
from __future__ import annotations

from collections.abc import Callable, Sequence
from contextlib import AbstractContextManager, contextmanager, nullcontext
from dataclasses import dataclass
import struct
import sys
import time
from typing import TYPE_CHECKING, NamedTuple

import pytest

from bench import preflight, preserve_layout
from bench.fixture import (
    TARGET_MAIN_S3,
    CapturedEdge,
    CaptureStopResult,
    ChannelSummary,
    ClockReading,
    GpioMode,
    check_disarm_to_safe,
    check_reversal_rule,
    measure_watchdog_active_window,
    verify_bracketed_clock,
    verify_host_clock,
)
from bench.measured_fixture import FixtureProfile
from hil._helpers import UART_COMM_DIR

if str(UART_COMM_DIR) not in sys.path:
    sys.path.insert(0, str(UART_COMM_DIR))

from protocol import CORE_PROTOCOL_VERSION, command_group_payload, decode_time_reply, time_ping_payload

if TYPE_CHECKING:
    from smoke_core_firmware import Client

PID, PWM_DIR, QUAD, SERVO, MOCK_FB = 0x20, 0x21, 0x22, 0x23, 113
PWM_DIR_UNIT, QUAD_UNIT, SERVO_DISARM_MODE, HOLD_PARK = 6, 9, 10, 1
SAFETY_PWM_HZ = 5000


@dataclass(frozen=True)
class Board:
    """What the shared measurements need to know about the board under test."""
    open_client: Callable[[], Client]           # a protocol client that is ready for requests
    pwm_chan: int                               # the Pico capture channels of the signals
    dir_chan: int
    servo_chan: int
    pwm_pins: tuple[int, int] = (0, 0)          # PWM and DIR
    pwm_unit: int = 0
    servo_pin: int = 0
    servo_units: tuple[str, ...] = ()           # the servo's timer params, as ITEM=VALUE
    cadence_hz: float | None = None             # the PWM rate the edge checks also verify, if any
    signals: Callable[[], AbstractContextManager] = nullcontext   # retires the Pico's signals on exit

    @property
    def pwm_mask(self) -> int:
        return 1 << self.pwm_chan

    @property
    def pwm_dir_mask(self) -> int:
        return self.pwm_mask | 1 << self.dir_chan

    @property
    def servo_mask(self) -> int:
        return 1 << self.servo_chan


# --- Capture and clock helpers -------------------------------------------------

def capture_window(fix, chan_mask: int, duration_s: float) -> CaptureStopResult:
    fix.capture_start(chan_mask, stream_bulk=False)
    time.sleep(duration_s)
    return fix.capture_stop()


def poll_bulk_for(fix, duration_s: float) -> None:
    deadline = time.monotonic() + duration_s
    while time.monotonic() < deadline:
        fix.poll_bulk(duration_s=min(0.02, max(0.0, deadline - time.monotonic())))


def us_to_capture_tick(uptime_us: int, start_uptime_us: int, tick_hz: int, margin_us: int) -> int:
    delta_us = uptime_us - start_uptime_us + margin_us
    return max(0, (delta_us * tick_hz) // 1_000_000)


class Bracket(NamedTuple):
    """The capture ticks an event lies between, from Pico clock readings before and after it."""
    earliest: int
    latest: int


def bracket_ticks(before: ClockReading, after: ClockReading, start_uptime_us: int, tick_hz: int) -> Bracket:
    return Bracket(us_to_capture_tick(before.uptime_us, start_uptime_us, tick_hz, margin_us=-50),
                   us_to_capture_tick(after.uptime_us, start_uptime_us, tick_hz, margin_us=50))


class Pulse(NamedTuple):
    count: int
    mean_us: float
    min_us: float
    max_us: float


def servo_pulse(ch: ChannelSummary, tick_hz: int) -> Pulse:
    """The high pulses of a channel that starts and ends low, or is cut at either end."""
    count = (ch.edges - ch.initial_level - ch.final_level) // 2
    assert count > 0, ch
    return Pulse(count, (ch.high_sum_ticks / count) * 1e6 / tick_hz,
                 ch.min_high_ticks * 1e6 / tick_hz, ch.max_high_ticks * 1e6 / tick_hz)


def is_low(ch: ChannelSummary) -> bool:
    """The channel was low for the whole capture."""
    return ch.overflow_count == 0 and ch.edges == 0 and ch.initial_level == 0 and ch.final_level == 0


def check_pwm(ch: ChannelSummary, tick_hz: int, *, hz: float, duty: float, tol_duty: float) -> tuple[float, float]:
    """The measured rate and duty, checked: the rate within 1 %, the duty within `tol_duty`."""
    assert ch.overflow_count == 0, ch
    meas_hz, meas_duty = ch.avg_freq_hz(tick_hz), ch.avg_duty()
    assert meas_hz is not None and abs(meas_hz - hz) / hz <= 0.01, (hz, meas_hz)
    assert meas_duty is not None and abs(meas_duty - duty) <= tol_duty, (hz, duty, meas_duty)
    return meas_hz, meas_duty


def check_self_qualification(qual) -> None:
    assert qual.overall_pass, qual.to_dict()
    assert qual.handoff_ok, qual.to_dict()
    assert qual.clk_pass, qual.to_dict()
    assert qual.quad_tx_underruns == 0, qual.to_dict()
    assert all(p.passed for p in qual.pwm), qual.to_dict()
    assert all(q.passed for q in qual.quad), qual.to_dict()


# --- The protocol client -------------------------------------------------------

@contextmanager
def client_session(board: Board):
    client = board.open_client()
    try:
        yield client
    finally:
        client.serial.close()
        time.sleep(0.05)


def device_status(client: Client, *, flush: bool = False) -> dict[str, int]:
    if flush:
        client.proto.reset_input()
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        kind, payload = client.proto.read_frame(timeout=max(0.01, deadline - time.monotonic()))
        if kind == 0x80 and len(payload) >= 19 and payload[0] == CORE_PROTOCOL_VERSION:
            return {
                'arm_state': payload[12],
                'uptime_us': int.from_bytes(payload[4:12], 'little'),
                'last_disarm_reason': payload[-1],
            }
    raise TimeoutError('the status frame did not arrive')


def ordered_time_and_pico_clock(client: Client, fix, ident: int) -> tuple[tuple[int, int], ClockReading]:
    """The device's (RX, TX) times of one TIME_PING, then the Pico's clock."""
    from smoke_protocol_firmware import TIME_REQUEST, TIME_RESPONSE

    client.proto.send_command(TIME_REQUEST, time_ping_payload(ident))
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        kind, payload = client.proto.read_frame(timeout=max(0.01, deadline - time.monotonic()))
        if kind == TIME_RESPONSE:
            echoed, rx_us, tx_us = decode_time_reply(payload)
            assert echoed == ident and 0 < rx_us <= tx_us
            return (rx_us, tx_us), fix.get_clock()
    raise TimeoutError('the TIME_PING reply timed out')


class DutyGroup:
    """The command group of one PID's open-loop duty, over the protocol client."""

    def __init__(self, client: Client, pid: int):
        group = client.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
        self.client, self.epoch, self.channel, self.counter = client, group[0], group[1], 0

    def send(self, duty: float) -> None:
        value = struct.unpack('<I', struct.pack('<f', duty))[0]
        self.client.proto.send_command(self.channel, command_group_payload(self.epoch, self.counter, (value,)))
        self.counter += 1


def arm(client: Client) -> None:
    client.request(1, 2)


def disarm(client: Client) -> None:
    client.request(1, 3, msg_type=0x03)


def clear_groups(client: Client) -> None:
    client.request(5, 5, b'\x00')


# --- Layouts -------------------------------------------------------------------

@contextmanager
def temporary_layout(device, board: Board, temporary: Sequence[tuple[int, str]]):
    """Add the (type, label) instances to loop 0; the saved layout is restored at the end."""
    info, snapshot = preflight(device)
    snapshot.temporary = list(temporary)
    with preserve_layout(device, info, snapshot, abort_capture=True), board.signals():
        yield [device('add', type_, label, 0)['instance'] for type_, label in temporary]


def configure_motor(device, board: Board, fb: int, pwm: int, pid: int, *, hz: int) -> None:
    pwm_pin, dir_pin = board.pwm_pins
    device('set',
           f'{PWM_DIR}:{pwm}:1={pwm_pin}',
           f'{PWM_DIR}:{pwm}:2={dir_pin}',
           f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={board.pwm_unit}',
           f'{PWM_DIR}:{pwm}:5={hz}')
    device('set',
           f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
           f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')


def configure_servo(device, board: Board, srv: int) -> None:
    device('set',
           f'{SERVO}:{srv}:1={board.servo_pin}',
           f'{SERVO}:{srv}:2=50',
           *(f'{SERVO}:{srv}:{unit}' for unit in board.servo_units))


def servo_range(srv: int) -> tuple[str, ...]:
    """The params that map -1..1 to 1000..2000 us."""
    return (f'{SERVO}:{srv}:3=1000',
            f'{SERVO}:{srv}:4=2000',
            f'{SERVO}:{srv}:5=-1.0',
            f'{SERVO}:{srv}:6=1.0',
            f'{SERVO}:{srv}:7=-1.0',
            f'{SERVO}:{srv}:8=1.0')


@contextmanager
def armed(device, *items: str):
    """Command `items` in group 0 and arm; disarm and clear the group at the end."""
    device('cmd-config', 0, 0, *items)
    device('arm')
    try:
        yield
    finally:
        device('disarm')
        device('cmd-clear', 0)


# --- Measurements --------------------------------------------------------------

def measure_pwm_sweep(device, fixture, board: Board, labels: Sequence[str], *,
                      tol_duty: Callable[[int], float]) -> list[dict]:
    """PWM rate, duty and DIR level at 5, 20 and 100 kHz, forward and reverse."""
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    def capture():
        stop = capture_window(fixture.client, board.pwm_dir_mask, 0.12)
        ch_pwm, ch_dir = stop.channels[0], stop.channels[1]
        assert ch_pwm.chan == board.pwm_chan and ch_dir.chan == board.dir_chan, stop
        assert ch_dir.overflow_count == 0 and ch_dir.edges == 0, ch_dir
        return ch_pwm, ch_dir

    with temporary_layout(device, board, tuple(zip((MOCK_FB, PWM_DIR, PID), labels, strict=True))) as (fb, pwm, pid):
        configure_motor(device, board, fb, pwm, pid, hz=5000)
        device('set', '0:0:4=2000')
        for freq in (5000, 20000, 100000):
            device('set', f'{PWM_DIR}:{pwm}:5={freq}')
            device.reboot()
            with armed(device, f'{PID}:{pid}:514'):
                for seq, duty in enumerate((0.25, 0.50, 0.75)):
                    device('cmd-send', 0, seq, str(duty))
                    ch_pwm, ch_dir = capture()
                    meas_hz, meas_duty = check_pwm(ch_pwm, tick_hz, hz=freq, duty=duty, tol_duty=tol_duty(freq))
                    assert ch_dir.final_level == 0, ch_dir
                    measurements.append({'freq_hz': freq, 'duty': duty, 'meas_hz': meas_hz, 'meas_duty': meas_duty})

                device('cmd-send', 0, 10, '-0.50')
                ch_pwm, ch_dir = capture()
                assert ch_dir.initial_level == 1 and ch_dir.final_level == 1, ch_dir
                meas_hz, meas_duty = check_pwm(ch_pwm, tick_hz, hz=freq, duty=0.50, tol_duty=tol_duty(freq))
                measurements.append({'freq_hz': freq, 'duty': -0.50, 'dir_level': ch_dir.final_level,
                                     'meas_hz': meas_hz, 'meas_duty': meas_duty})
    return measurements


def measure_servo_sweep(device, fixture, board: Board, label: str) -> list[dict]:
    """Servo pulses at 50, 100 and 333 Hz, then what DISARM does with stop_pwm and hold_park."""
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    def capture(duration_s: float) -> ChannelSummary:
        ch = capture_window(fixture.client, board.servo_mask, duration_s).channels[0]
        assert ch.chan == board.servo_chan and ch.overflow_count == 0, ch
        return ch

    def capture_after_disarm(position: str) -> ChannelSummary:
        device('arm')
        device('cmd-send', 0, 0, position)
        time.sleep(0.05)
        device('disarm')
        time.sleep(0.03)
        return capture(0.25)

    with temporary_layout(device, board, ((SERVO, label),)) as (srv,):
        configure_servo(device, board, srv)
        device('set', '0:0:4=2000')
        device.reboot()
        device('set', *servo_range(srv), f'{SERVO}:{srv}:{SERVO_DISARM_MODE}=0', f'{SERVO}:{srv}:11=0.0')

        for freq in (50, 100, 333):
            device('set', f'{SERVO}:{srv}:2={freq}')
            device.reboot()
            with armed(device, f'{SERVO}:{srv}:512'):
                duration_s = 0.30 if freq == 50 else 0.15
                width_tol = 1.0 if freq == 50 else 3.0
                for seq, (pos, target_us) in enumerate(((-1.0, 1000.0), (0.0, 1500.0), (1.0, 2000.0))):
                    device('cmd-send', 0, seq, str(pos))
                    time.sleep(0.03)
                    ch = capture(duration_s)
                    pulse = servo_pulse(ch, tick_hz)
                    assert pulse.count >= 3, ch
                    meas_hz = ch.avg_freq_hz(tick_hz)
                    assert meas_hz is not None and abs(meas_hz - freq) / freq <= 0.01, (freq, meas_hz)
                    assert abs(pulse.mean_us - target_us) <= width_tol, (freq, target_us, pulse)
                    assert abs(pulse.min_us - target_us) <= 5.0 and abs(pulse.max_us - target_us) <= 5.0, pulse
                    measurements.append({'freq_hz': freq, 'target_us': target_us, 'meas_hz': meas_hz,
                                         'meas_us': pulse.mean_us})

        device('set', f'{SERVO}:{srv}:2=50')
        device.reboot()
        device('set', f'{SERVO}:{srv}:{SERVO_DISARM_MODE}=0')
        device('cmd-config', 0, 0, f'{SERVO}:{srv}:512')
        stopped = capture_after_disarm('0.0')
        assert is_low(stopped), stopped

        device('set', f'{SERVO}:{srv}:{SERVO_DISARM_MODE}={HOLD_PARK}', f'{SERVO}:{srv}:11=0.0')
        parked = capture_after_disarm('-1.0')
        device('cmd-clear', 0)
        pulse = servo_pulse(parked, tick_hz)
        assert abs(pulse.mean_us - 1500.0) <= 3.0, pulse
        assert abs(pulse.min_us - 1500.0) <= 5.0 and abs(pulse.max_us - 1500.0) <= 5.0, pulse
    return measurements


@contextmanager
def safety_motor(device, board: Board, labels: Sequence[str], *settings: str):
    """A PID on PWM at SAFETY_PWM_HZ, with `settings` live after a reboot; yields the PID's instance."""
    with temporary_layout(device, board, tuple(zip((MOCK_FB, PWM_DIR, PID), labels, strict=True))) as (fb, pwm, pid):
        configure_motor(device, board, fb, pwm, pid, hz=SAFETY_PWM_HZ)
        device('set', *settings)
        device.reboot()
        yield pid


def measure_reversal(device, fixture, board: Board, labels: Sequence[str], evidence) -> None:
    """DIR changes only while PWM is low, over three reversals at half duty."""
    fix = fixture.client
    with safety_motor(device, board, labels, '5:0:1=1000', '0:0:4=1000') as pid:
        with client_session(board) as client:
            group = DutyGroup(client, pid)
            arm(client)
            device_status(client)
            start = fix.capture_start(board.pwm_dir_mask, stream_bulk=True)
            for duty in (0.5, -0.5, 0.5, -0.5):
                group.send(duty)
                poll_bulk_for(fix, 0.08)
            disarm(client)
            poll_bulk_for(fix, 0.05)
            fix.capture_stop()
            clear_groups(client)

        reversal = check_reversal_rule(
            fix.drain_edges(board.pwm_chan),
            fix.drain_edges(board.dir_chan),
            capture_tick_hz=fixture.hello.capture_tick_hz,
            min_zero_period_s=1.0 / SAFETY_PWM_HZ,
            initial_pwm_level=(start.initial_levels >> board.pwm_chan) & 1,
            capture_start_tick=0,
            expected_pwm_hz=board.cadence_hz,
        )
        assert reversal['dir_transitions'] >= 3, reversal
        evidence.metric('reversal', reversal)


def measure_disarm_latency(device, fixture, board: Board, labels: Sequence[str], evidence) -> None:
    """From the DISARM reply to PWM low, at most 10 ms."""
    fix, tick_hz = fixture.client, fixture.hello.capture_tick_hz
    with safety_motor(device, board, labels, '0:0:4=1000') as pid:
        with client_session(board) as client:
            _, clk_sync = ordered_time_and_pico_clock(client, fix, 0x4100)
            group = DutyGroup(client, pid)
            arm(client)
            device_status(client)
            start = fix.capture_start(board.pwm_mask, stream_bulk=True)
            assert clk_sync.uptime_us <= start.start_uptime_us
            group.send(0.5)
            poll_bulk_for(fix, 0.08)

            before = fix.get_clock()
            disarm(client)
            after = fix.get_clock()
            poll_bulk_for(fix, 0.30)
            stop = fix.capture_stop()
            status = device_status(client, flush=True)
            assert status['arm_state'] == 0, status
            clear_groups(client)

        edges = fix.drain_edges(board.pwm_chan)
        assert edges and edges[-1].level == 0
        reply = bracket_ticks(before, after, start.start_uptime_us, tick_hz)
        worst_s = max(0, edges[-1].tick64 - reply.earliest) / tick_hz
        best_s = max(0, edges[-1].tick64 - reply.latest) / tick_hz
        if best_s <= 0.010 < worst_s:
            pytest.fail(f'DISARM reply uncertainty straddles 10 ms limit ({best_s*1e3:.3f}..{worst_s*1e3:.3f} ms)')
        evidence.metric('disarm_latency_s', check_disarm_to_safe(
            edges,
            disarm_reply_ticks=reply,
            capture_start_tick=0,
            observation_end_tick=us_to_capture_tick(stop.stop_uptime_us, start.start_uptime_us, tick_hz, margin_us=0),
            capture_tick_hz=tick_hz,
            initial_level=(start.initial_levels >> board.pwm_chan) & 1,
            max_latency_s=0.010,
            expected_pwm_hz=board.cadence_hz,
        ))


class WatchdogRun(NamedTuple):
    edges: list[CapturedEdge]
    stimulus: Bracket      # when the last command arrived
    active_s: float        # from the earliest stimulus to the last falling edge


def measure_watchdog(device, fixture, board: Board, labels: Sequence[str], evidence,
                     clock_after: Callable[[Client], ClockReading]) -> WatchdogRun:
    """One command, then silence with a 100 ms watchdog: the PWM stops and stays off.

    `clock_after` gives the Pico's clock once the command has surely arrived.
    """
    fix, tick_hz = fixture.client, fixture.hello.capture_tick_hz
    with safety_motor(device, board, labels, '0:0:4=100') as pid:
        with client_session(board) as client:
            _, clk_sync = ordered_time_and_pico_clock(client, fix, 0x4200)
            group = DutyGroup(client, pid)
            start = fix.capture_start(board.pwm_mask, stream_bulk=True)
            assert clk_sync.uptime_us <= start.start_uptime_us
            assert ((start.initial_levels >> board.pwm_chan) & 1) == 0
            arm(client)
            poll_bulk_for(fix, 0.02)

            before = fix.get_clock()
            group.send(0.5)
            after = clock_after(client)

            poll_bulk_for(fix, 0.40)
            stop = fix.capture_stop()
            status = device_status(client, flush=True)
            assert status['arm_state'] == 0 and status['last_disarm_reason'] == 2, status
            clear_groups(client)

        edges = fix.drain_edges(board.pwm_chan)
        stimulus = bracket_ticks(before, after, start.start_uptime_us, tick_hz)
        active_s, stray = measure_watchdog_active_window(
            edges,
            capture_tick_hz=tick_hz,
            capture_start_tick=0,
            stimulus_tick=stimulus.earliest,
            shutdown_tick=stimulus.latest + int(0.115 * tick_hz),
            observation_end_tick=us_to_capture_tick(stop.stop_uptime_us, start.start_uptime_us, tick_hz, margin_us=0),
            expected_pwm_hz=board.cadence_hz,
        )
        evidence.metric('watchdog_active_s', active_s)
        assert stray == 0, stray
    return WatchdogRun(edges, stimulus, active_s)


class EncoderRig:
    """The encoder under test and the Pico pins that drive it."""

    def __init__(self, device, fix, pins: tuple[int, int], target_id: int = TARGET_MAIN_S3):
        self.device, self.fix, self.pins, self.target_id = device, fix, pins, target_id
        self.instance = -1

    def add(self, label: str, enc_a: int, enc_b: int, unit: int) -> int:
        self.instance = self.device('add', QUAD, label, 0)['instance']
        enc = f'{QUAD}:{self.instance}'
        self.device('set', f'{enc}:1={enc_a}', f'{enc}:2={enc_b}', f'{enc}:3=false', f'{enc}:8=100',
                    f'{enc}:{QUAD_UNIT}={unit}')
        self.hold_low()
        self._restart()
        return self.instance

    def _restart(self) -> None:
        self.device.reboot()
        self.device('sub-config', 0, 0, 1, f'{QUAD}:{self.instance}:258')

    def set_filter(self, ns: int) -> None:
        self.device('set', f'{QUAD}:{self.instance}:8={ns}')
        self._restart()

    def count(self) -> int:
        return int(self.device('sub-stream', 0)['typed_values'][0])

    def _drive(self, mode: GpioMode) -> None:
        for pin in self.pins:
            self.fix.gpio_config(pin, mode, initial_level=0)
        assert self.fix.gpio_read(sum(1 << pin for pin in self.pins)).levels_mask == 0

    def hold_low(self) -> None:
        self._drive(GpioMode.OUTPUT)

    def prepare_start(self) -> None:
        self.hold_low()
        self._drive(GpioMode.INPUT_PULL_DOWN)

    def _wait_done(self, timeout_s: float = 5.0):
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            status = self.fix.quad_status()
            if not status.active:
                return status
            time.sleep(0.01)
        raise AssertionError('quad generator did not finish within timeout')

    def run_edges(self, edge_hz: int, direction: int, count: int, **glitches: int) -> int:
        """The change of the device's count over `count` edges."""
        self.prepare_start()
        time.sleep(0.05)
        first = self.count()
        self.fix.quad_start(edge_hz, dir=direction, edge_count=count, target_id=self.target_id, **glitches)
        status = self._wait_done()
        assert status.tx_underrun_count == 0, status
        time.sleep(0.05)
        last = self.count()
        stop = self.fix.quad_stop()
        every = glitches.get('glitch_every_n', 0)
        assert stop.edges_emitted == count and stop.tx_underrun_count == 0, stop
        assert stop.glitches_emitted == (count // every if every else 0), stop
        self.hold_low()
        return last - first

    def burst(self):
        """(200 glitches of 400 ns on a stationary encoder, the change of the device's count)."""
        self.prepare_start()
        time.sleep(0.02)
        first = self.count()
        result = self.fix.quad_glitch(1, 400, 5000, 200, target_id=self.target_id)
        self.hold_low()
        time.sleep(0.02)
        return result, self.count() - first

    def check_counting(self) -> dict[str, int]:
        """Counts past the int16 range both ways, at 500 kHz, and inverted."""
        metrics = {}
        for name, edge_hz, direction, count in (('pos_70k', 100_000, 1, 70_000), ('neg_70k', 100_000, -1, 70_000),
                                                ('pos_500k_100k', 500_000, 1, 100_000)):
            metrics[name] = self.run_edges(edge_hz, direction, count)
            assert metrics[name] == direction * count, (name, metrics[name])
        self.device('set', f'{QUAD}:{self.instance}:7=true')
        metrics['invert_4k'] = self.run_edges(100_000, 1, 4_000)
        assert metrics['invert_4k'] == -4_000, metrics
        self.device('set', f'{QUAD}:{self.instance}:7=false')
        return metrics


@contextmanager
def cross_clock_signals(device, fixture, board: Board, labels: Sequence[str], *, after_reboot=None):
    """25 kHz PWM and a 50 Hz servo in one capture, each within 0.2 %; yields the metrics inside the layout."""
    tick_hz = fixture.hello.capture_tick_hz
    temporary = tuple(zip((MOCK_FB, PWM_DIR, PID, SERVO), labels, strict=True))
    with temporary_layout(device, board, temporary) as (fb, pwm, pid, srv):
        configure_motor(device, board, fb, pwm, pid, hz=25000)
        configure_servo(device, board, srv)
        device('set', '0:0:4=2000')
        device.reboot()
        if after_reboot is not None:
            after_reboot()
        device('set', *servo_range(srv))
        with armed(device, f'{PID}:{pid}:514', f'{SERVO}:{srv}:512'):
            device('cmd-send', 0, 0, '0.5', '0.0')
            stop = capture_window(fixture.client, board.pwm_mask | board.servo_mask, 0.35)

        ch_pwm, ch_srv = stop.channels[0], stop.channels[1]
        assert ch_pwm.chan == board.pwm_chan and ch_srv.chan == board.servo_chan, stop
        assert ch_pwm.overflow_count == 0 and ch_srv.overflow_count == 0, stop
        pwm_hz, servo_hz = ch_pwm.avg_freq_hz(tick_hz), ch_srv.avg_freq_hz(tick_hz)
        servo_us = servo_pulse(ch_srv, tick_hz).mean_us
        assert pwm_hz is not None and abs(pwm_hz - 25000.0) / 25000.0 <= 0.002, pwm_hz
        assert servo_hz is not None and abs(servo_hz - 50.0) / 50.0 <= 0.002, servo_hz
        assert abs(servo_us - 1500.0) <= 1.0, servo_us
        yield {'pwm_hz': pwm_hz, 'servo_hz': servo_hz, 'servo_us': servo_us}


def check_chopped_encoder(rig: EncoderRig) -> dict[str, int]:
    # Inversions chop A into pulses of at most 600 ns. 512 steps fit in one DMA buffer.
    chopped = dict(glitch_width_ns=400, glitch_every_n=1, glitch_chan_mask=1)
    rig.set_filter(0)
    unfiltered = rig.run_edges(1_000_000, 1, 512, **chopped)
    assert unfiltered == 512, unfiltered
    rig.set_filter(1000)
    clean = rig.run_edges(1_000_000, 1, 512)
    assert clean == 512, clean
    filtered = rig.run_edges(1_000_000, 1, 512, **chopped)
    assert filtered == 0, filtered
    return dict(chopped_unfiltered=unfiltered, clean_1000ns_filter=clean, chopped_1000ns_filter=filtered)


def measure_encoder(rig: EncoderRig, profile: FixtureProfile) -> dict[str, int]:
    metrics = rig.check_counting()
    if profile.encoder_filter_caps:
        metrics.update(check_chopped_encoder(rig))
    else:
        rig.set_filter(1000)

    stream = rig.run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1)
    assert stream == 2_000, stream
    burst, burst_delta = rig.burst()
    if not profile.encoder_filter_caps:
        assert burst.emitted == 200 and burst.tx_underrun_count == 0, burst
    assert burst_delta == 0, burst_delta
    metrics.update(glitch_1000ns_stream=stream, glitch_1000ns_burst_delta=burst_delta)

    rig.set_filter(10000)
    if profile.encoder_filter_caps:
        diags = [entry for entry in rig.device('diag-entries')
                 if entry['source'] == QUAD and entry['code'] == 3 and entry['instance'] == rig.instance]
        assert len(diags) == 1 and diags[0]['count'] == 1, diags
        metrics['glitch_capped_count'] = diags[0]['count']

    rejected = rig.run_edges(profile.encoder_reject_hz, 1, 4_000)
    assert rejected == 0, rejected
    passed = rig.run_edges(profile.encoder_pass_hz, 1, 4_000)
    assert passed == 4_000, passed
    metrics[f'glitch_10000ns_{profile.encoder_reject_hz // 1000}k'] = rejected
    metrics[f'glitch_10000ns_{profile.encoder_pass_hz // 1000}k'] = passed
    return metrics


CLOCK_MIN_S, CLOCK_WINDOW_S, CLOCK_MAX_REL_ERR = 60.0, 60.5, 0.005


def wait_for_clock_window(start: ClockReading) -> None:
    remaining = CLOCK_WINDOW_S - (time.monotonic() - start.host_mid_s)
    if remaining > 0:
        time.sleep(remaining)


def sample_target_clock(board: Board, fix, ident: int):
    with client_session(board) as client:
        before = fix.get_clock()
        (_, tx_us), after = ordered_time_and_pico_clock(client, fix, ident)
    return (before.uptime_us, tx_us, after.uptime_us), before


def measure_cross_clock(device, fixture, board: Board, labels: Sequence[str], *, compare_target: bool) -> dict:
    fix = fixture.client
    if not compare_target:
        with cross_clock_signals(device, fixture, board, labels) as metrics:
            pass
        start = fixture.session_clock_start
        wait_for_clock_window(start)
        return {**metrics, 'host_clock': verify_host_clock(
            start, fix.get_clock(), min_window_s=CLOCK_MIN_S, max_rel_err=CLOCK_MAX_REL_ERR)}

    def begin():
        nonlocal start, pico_start
        start, pico_start = sample_target_clock(board, fix, 0x4300)

    # Bracket the first ping after the last layout reboot, before the output capture.
    # Close the raw client during capture so the CLI can use the same port.
    start = pico_start = None
    with cross_clock_signals(device, fixture, board, labels, after_reboot=begin) as metrics:
        assert start is not None and pico_start is not None
        wait_for_clock_window(pico_start)
        end, pico_end = sample_target_clock(board, fix, 0x4301)
    return {
        **metrics,
        'h723_clock_brackets_us': (start, end),
        'h723_clock': verify_bracketed_clock(start, end, min_window_s=CLOCK_MIN_S, max_rel_err=CLOCK_MAX_REL_ERR),
        'host_clock': verify_host_clock(pico_start, pico_end, min_window_s=CLOCK_MIN_S, max_rel_err=CLOCK_MAX_REL_ERR),
    }
