"""Measured RP2350 Fixture Protocol v4 HIL tests on the WeAct MiniSTM32H723 (M10b)."""
from __future__ import annotations

from contextlib import ExitStack, contextmanager
from pathlib import Path
import struct
import sys
import time
from typing import TYPE_CHECKING

import pytest

from bench import h723_pins, preflight, preserve_layout, wait_until
from bench.fixture import (
    H723_CAP_DIR,
    H723_CAP_PWM,
    H723_CAP_PWMB,
    H723_CAP_SERVO,
    TARGET_H723,
    GpioMode,
    check_disarm_to_safe,
    check_reversal_rule,
    measure_watchdog_active_window,
    verify_bracketed_clock,
    verify_host_clock,
)

UART_COMM_DIR = Path(__file__).resolve().parents[3] / 'firmware' / 'test' / 'uart_comm'
if str(UART_COMM_DIR) not in sys.path:
    sys.path.insert(0, str(UART_COMM_DIR))

from protocol import CORE_PROTOCOL_VERSION, UartCommProto, command_group_payload, decode_time_reply, time_ping_payload  # noqa: E402

if TYPE_CHECKING:
    from smoke_core_firmware import Client

PID, PWM_DIR, QUAD, SERVO, MOCK_FB = 0x20, 0x21, 0x22, 0x23, 113
PWM_DIR_UNIT, QUAD_UNIT, SERVO_UNIT, SERVO_DISARM_MODE, HOLD_PARK = 6, 9, 14, 10, 1
ACTION_SERVO_RELEASE = 768
H723_CAP_PWM_MASK = 1 << H723_CAP_PWM
H723_CAP_DIR_MASK = 1 << H723_CAP_DIR
H723_CAP_SERVO_MASK = 1 << H723_CAP_SERVO
H723_CAP_PWMB_MASK = 1 << H723_CAP_PWMB
H723_PWM_DIR_MASK = H723_CAP_PWM_MASK | H723_CAP_DIR_MASK
H723_SHARED_PWM_MASK = H723_CAP_PWM_MASK | H723_CAP_PWMB_MASK
H723_CROSS_CLOCK_MASK = H723_CAP_PWM_MASK | H723_CAP_SERVO_MASK
H723_QUAD_PINS = (14, 15)
H723_QUAD_PIN_MASK = (1 << 14) | (1 << 15)
SAFETY_PWM_HZ = 5000


def _capture_window(fix, chan_mask: int, duration_s: float):
    fix.capture_start(chan_mask, stream_bulk=False)
    time.sleep(duration_s)
    return fix.capture_stop()


@contextmanager
def _fixture_signals(fix):
    """Retire Pico operations before the outer H723 layout guard restores pins."""
    try:
        yield
    finally:
        failure = sys.exception()
        try:
            fix.stop_signals()
        except Exception as cleanup:
            if failure is None:
                raise
            failure.add_note(f'Pico cleanup also failed: {cleanup}')


def _wait_quad_done(fix, timeout_s: float = 5.0):
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        st = fix.quad_status()
        if not st.active:
            return st
        time.sleep(0.01)
    raise AssertionError('quad generator did not finish within timeout')


def _poll_bulk_for(fix, duration_s: float) -> None:
    deadline = time.monotonic() + duration_s
    while time.monotonic() < deadline:
        fix.poll_bulk(duration_s=min(0.02, max(0.0, deadline - time.monotonic())))


def _us_to_capture_tick(uptime_us: int, start_uptime_us: int, tick_hz: int, margin_us: int = 50) -> int:
    delta_us = uptime_us - start_uptime_us + margin_us
    return max(0, (delta_us * tick_hz) // 1_000_000)


def _open_h723_cdc_client(port_spec, timeout_s: float = 15.0) -> Client:
    from smoke_core_firmware import Client
    from smoke_h723_cdc import open_cdc

    port = wait_until(lambda: port_spec.resolve(), 'H723 USB CDC protocol port', timeout=timeout_s)
    ser = open_cdc(port, retry_s=3.0)
    client = Client.__new__(Client)
    client.serial = ser
    client.proto = UartCommProto(ser)
    client.seq = 0
    deadline = time.monotonic() + timeout_s
    while True:
        try:
            client.request(1, 1)
            return client
        except (TimeoutError, AssertionError):
            if time.monotonic() >= deadline:
                ser.close()
                raise
            time.sleep(0.2)


def _h723_status(client: Client, *, flush: bool = False) -> dict[str, int]:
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
    raise TimeoutError('H723 status frame did not arrive')


def _ordered_h723_time_and_pico_clock(client: Client, fix, ident: int):
    from smoke_protocol_firmware import TIME_REQUEST, TIME_RESPONSE

    client.proto.send_command(TIME_REQUEST, time_ping_payload(ident))
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        kind, payload = client.proto.read_frame(timeout=max(0.01, deadline - time.monotonic()))
        if kind == TIME_RESPONSE:
            echoed, rx_us, tx_us = decode_time_reply(payload)
            assert echoed == ident and 0 < rx_us <= tx_us
            return (rx_us, tx_us), fix.get_clock()
    raise TimeoutError('H723 TIME_PING reply timed out')


def _bracket_h723_clock(client: Client, fix, ident: int):
    """Bracket the H723 TIME_PING TX timestamp with Pico uptimes."""
    before = fix.get_clock()
    (_, tx_us), after = _ordered_h723_time_and_pico_clock(client, fix, ident)
    return (before.uptime_us, tx_us, after.uptime_us), before


def _servo_pin_and_timer(pin_code: int, preferred_timer: int | None = None) -> int:
    return h723_pins.timer_for(pin_code, preferred=preferred_timer)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-PICO',),
)
def test_h723_fixture_self_qualification(fixture, evidence):
    qual = fixture.client.self_qual()
    evidence.metric('hello', fixture.hello.to_dict())
    evidence.metric('self_qual', qual.to_dict())
    assert qual.overall_pass, qual.to_dict()
    assert qual.handoff_ok, qual.to_dict()
    assert qual.clk_pass, qual.to_dict()
    assert qual.quad_tx_underruns == 0, qual.to_dict()
    assert len(qual.pwm) == 4 and all(p.passed for p in qual.pwm), qual.to_dict()
    assert len(qual.quad) == 2 and all(q.passed for q in qual.quad), qual.to_dict()


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-PWM',),
)
def test_h723_fixture_pwm(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'h723_pwm_fb'), (PWM_DIR, 'h723_pwm'), (PID, 'h723_pwm_pid')]
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    pwm_unit = h723_pins.pwm_timer(pwm_pin)
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb = device('add', MOCK_FB, 'h723_pwm_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'h723_pwm', 0)['instance']
        pid = device('add', PID, 'h723_pwm_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={pwm_pin}',
               f'{PWM_DIR}:{pwm}:2={dir_pin}',
               f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={pwm_unit}',
               f'{PWM_DIR}:{pwm}:5=5000')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '0:0:4=2000')

        for freq in (5000, 20000, 100000):
            device('set', f'{PWM_DIR}:{pwm}:5={freq}')
            device.reboot()
            device('cmd-config', 0, 0, f'{PID}:{pid}:514')
            device('arm')
            try:
                # Absolute duty tolerance (one percentage point) covers capture
                # quantization even at 100 kHz (300 Pico ticks per period).
                tol_duty = 0.01
                for seq, duty in enumerate((0.25, 0.50, 0.75)):
                    device('cmd-send', 0, seq, str(duty))
                    stop = _capture_window(fixture.client, H723_PWM_DIR_MASK, 0.12)
                    ch_pwm, ch_dir = stop.channels[0], stop.channels[1]
                    assert ch_pwm.chan == H723_CAP_PWM and ch_dir.chan == H723_CAP_DIR
                    assert ch_pwm.overflow_count == 0 and ch_dir.overflow_count == 0, stop
                    meas_hz = ch_pwm.avg_freq_hz(tick_hz)
                    meas_duty = ch_pwm.avg_duty()
                    assert meas_hz is not None and abs(meas_hz - freq) / freq <= 0.01, (freq, meas_hz)
                    assert meas_duty is not None and abs(meas_duty - duty) <= tol_duty, (freq, duty, meas_duty)
                    assert ch_dir.edges == 0 and ch_dir.final_level == 0, ch_dir
                    measurements.append({'freq_hz': freq, 'duty': duty, 'meas_hz': meas_hz, 'meas_duty': meas_duty})

                device('cmd-send', 0, 10, '-0.50')
                stop_rev = _capture_window(fixture.client, H723_PWM_DIR_MASK, 0.12)
                ch_pwm, ch_dir = stop_rev.channels[0], stop_rev.channels[1]
                assert ch_pwm.overflow_count == 0 and ch_dir.overflow_count == 0, stop_rev
                assert ch_dir.edges == 0 and ch_dir.initial_level == 1 and ch_dir.final_level == 1, ch_dir
                meas_hz = ch_pwm.avg_freq_hz(tick_hz)
                meas_duty = ch_pwm.avg_duty()
                assert meas_hz is not None and abs(meas_hz - freq) / freq <= 0.01, (freq, meas_hz)
                assert meas_duty is not None and abs(meas_duty - 0.50) <= tol_duty, (freq, meas_duty)
                measurements.append({'freq_hz': freq, 'duty': -0.50, 'dir_level': ch_dir.final_level,
                                     'meas_hz': meas_hz, 'meas_duty': meas_duty})
            finally:
                device('disarm')
                device('cmd-clear', 0)

    evidence.metric('pwm_sweep', measurements)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-SERVO',),
)
def test_h723_fixture_servo(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(SERVO, 'h723_servo')]
    servo_pin = inv.fixture_pin_for('servo')
    # PA3 reaches TIM2 and advanced/MOE TIM15; prefer TIM15 when available so MOE (multi_controller/D-158) is covered.
    preferred = 15 if any(t == 15 for t, _ in h723_pins.timers(servo_pin)) else None
    servo_unit = _servo_pin_and_timer(servo_pin, preferred)
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        srv = device('add', SERVO, 'h723_servo', 0)['instance']
        device('set',
               f'{SERVO}:{srv}:1={servo_pin}',
               f'{SERVO}:{srv}:2=50',
               f'{SERVO}:{srv}:{SERVO_UNIT}={servo_unit}')
        device('set', '0:0:4=2000')
        device.reboot()
        device('set',
               f'{SERVO}:{srv}:3=1000',
               f'{SERVO}:{srv}:4=2000',
               f'{SERVO}:{srv}:5=-1.0',
               f'{SERVO}:{srv}:6=1.0',
               f'{SERVO}:{srv}:7=-1.0',
               f'{SERVO}:{srv}:8=1.0',
               f'{SERVO}:{srv}:{SERVO_DISARM_MODE}=0',
               f'{SERVO}:{srv}:11=0.0')

        for freq in (50, 100, 333):
            device('set', f'{SERVO}:{srv}:2={freq}')
            device.reboot()
            device('cmd-config', 0, 0, f'{SERVO}:{srv}:512')
            device('arm')
            try:
                dur = 0.30 if freq == 50 else 0.15
                width_tol = 1.0 if freq == 50 else 3.0
                for seq, (pos, target_us) in enumerate(((-1.0, 1000.0), (0.0, 1500.0), (1.0, 2000.0))):
                    device('cmd-send', 0, seq, str(pos))
                    time.sleep(0.03)
                    stop = _capture_window(fixture.client, H723_CAP_SERVO_MASK, dur)
                    ch = stop.channels[0]
                    assert ch.chan == H723_CAP_SERVO and ch.overflow_count == 0, ch
                    highs = (ch.edges - ch.initial_level - ch.final_level) // 2
                    assert highs >= 3, ch
                    meas_hz = ch.avg_freq_hz(tick_hz)
                    meas_us = (ch.high_sum_ticks / highs) * 1e6 / tick_hz
                    min_us = ch.min_high_ticks * 1e6 / tick_hz
                    max_us = ch.max_high_ticks * 1e6 / tick_hz
                    assert meas_hz is not None and abs(meas_hz - freq) / freq <= 0.01, (freq, meas_hz)
                    assert abs(meas_us - target_us) <= width_tol, (freq, target_us, meas_us)
                    assert abs(min_us - target_us) <= 5.0 and abs(max_us - target_us) <= 5.0, (min_us, max_us)
                    measurements.append({'freq_hz': freq, 'target_us': target_us, 'meas_hz': meas_hz, 'meas_us': meas_us})
            finally:
                device('disarm')
                device('cmd-clear', 0)

        device('set', f'{SERVO}:{srv}:2=50')
        device.reboot()
        device('set', f'{SERVO}:{srv}:{SERVO_DISARM_MODE}=0')
        device('cmd-config', 0, 0, f'{SERVO}:{srv}:512')
        device('arm')
        device('cmd-send', 0, 0, '0.0')
        time.sleep(0.05)
        device('disarm')
        time.sleep(0.03)
        stop_off = _capture_window(fixture.client, H723_CAP_SERVO_MASK, 0.25)
        ch_off = stop_off.channels[0]
        assert ch_off.overflow_count == 0 and ch_off.edges == 0 and ch_off.initial_level == 0 and ch_off.final_level == 0, ch_off

        device('set', f'{SERVO}:{srv}:{SERVO_DISARM_MODE}={HOLD_PARK}', f'{SERVO}:{srv}:11=0.0')
        device('arm')
        device('cmd-send', 0, 0, '-1.0')
        time.sleep(0.05)
        device('disarm')
        time.sleep(0.03)
        stop_park = _capture_window(fixture.client, H723_CAP_SERVO_MASK, 0.25)
        ch_park = stop_park.channels[0]
        device('cmd-clear', 0)
        assert ch_park.overflow_count == 0, ch_park
        highs = (ch_park.edges - ch_park.initial_level - ch_park.final_level) // 2
        park_us = (ch_park.high_sum_ticks / highs) * 1e6 / tick_hz
        min_park_us = ch_park.min_high_ticks * 1e6 / tick_hz
        max_park_us = ch_park.max_high_ticks * 1e6 / tick_hz
        assert abs(park_us - 1500.0) <= 3.0, park_us
        assert abs(min_park_us - 1500.0) <= 5.0 and abs(max_park_us - 1500.0) <= 5.0, (min_park_us, max_park_us)

    evidence.metric('servo_sweep', measurements)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-SHARED-FORCE',),
)
def test_h723_fixture_shared_timer(device, fixture, bench, evidence):
    """Shared-timer measurement (multi_controller/D-67): two PWM outputs on TIM4 output distinct duties
    simultaneously, and on two servos sharing TIM4 one releases via masked CCMRx force while
    the sibling keeps pulsing."""
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    pwmb_pin = inv.fixture_pin_for('pwm_b')
    dir_b_pin = inv.pin_for('dir_b')
    shared_unit = h723_pins.pwm_timer(pwm_pin)
    assert h723_pins.pwm_timer(pwmb_pin) == shared_unit
    tick_hz = fixture.hello.capture_tick_hz

    snapshot.temporary = [
        (MOCK_FB, 'sh_fb_a'),
        (MOCK_FB, 'sh_fb_b'),
        (PWM_DIR, 'sh_pwm_a'),
        (PWM_DIR, 'sh_pwm_b'),
        (PID, 'sh_pid_a'),
        (PID, 'sh_pid_b'),
    ]
    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb_a = device('add', MOCK_FB, 'sh_fb_a', 0)['instance']
        fb_b = device('add', MOCK_FB, 'sh_fb_b', 0)['instance']
        pwm_a = device('add', PWM_DIR, 'sh_pwm_a', 0)['instance']
        pwm_b = device('add', PWM_DIR, 'sh_pwm_b', 0)['instance']
        pid_a = device('add', PID, 'sh_pid_a', 0)['instance']
        pid_b = device('add', PID, 'sh_pid_b', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm_a}:1={pwm_pin}', f'{PWM_DIR}:{pwm_a}:2={dir_pin}',
               f'{PWM_DIR}:{pwm_a}:{PWM_DIR_UNIT}={shared_unit}', f'{PWM_DIR}:{pwm_a}:5=20000',
               f'{PWM_DIR}:{pwm_b}:1={pwmb_pin}', f'{PWM_DIR}:{pwm_b}:2={dir_b_pin}',
               f'{PWM_DIR}:{pwm_b}:{PWM_DIR_UNIT}={shared_unit}', f'{PWM_DIR}:{pwm_b}:5=20000',
               f'{PID}:{pid_a}:1={(PWM_DIR << 8) | pwm_a}', f'{PID}:{pid_a}:2={(MOCK_FB << 8) | fb_a}',
               f'{PID}:{pid_b}:1={(PWM_DIR << 8) | pwm_b}', f'{PID}:{pid_b}:2={(MOCK_FB << 8) | fb_b}')
        device('set', '0:0:4=2000')
        device.reboot()

        disarmed = _capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.08)
        assert [c.chan for c in disarmed.channels] == [H723_CAP_PWM, H723_CAP_PWMB]
        assert all(c.edges == 0 and c.initial_level == 0 and c.final_level == 0 for c in disarmed.channels), disarmed

        device('cmd-config', 0, 0, f'{PID}:{pid_a}:514', f'{PID}:{pid_b}:514')
        device('arm')
        try:
            device('cmd-send', 0, 0, '0.25', '0.75')
            armed = _capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.12)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        ch_a, ch_b = armed.channels[0], armed.channels[1]
        assert ch_a.overflow_count == 0 and ch_b.overflow_count == 0, armed
        duty_a, duty_b = ch_a.avg_duty(), ch_b.avg_duty()
        freq_a, freq_b = ch_a.avg_freq_hz(tick_hz), ch_b.avg_freq_hz(tick_hz)
        assert freq_a is not None and abs(freq_a - 20000.0) / 20000.0 <= 0.01, freq_a
        assert freq_b is not None and abs(freq_b - 20000.0) / 20000.0 <= 0.01, freq_b
        assert duty_a is not None and abs(duty_a - 0.25) <= 0.01, duty_a
        assert duty_b is not None and abs(duty_b - 0.75) <= 0.01, duty_b

    # Now share TIM4 between two servos so one channel releases via masked CCMRx force while the other holds active.
    snapshot.temporary = [(SERVO, 'sh_srv_a'), (SERVO, 'sh_srv_b')]
    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        srv_a = device('add', SERVO, 'sh_srv_a', 0)['instance']
        srv_b = device('add', SERVO, 'sh_srv_b', 0)['instance']
        for srv, pin, disarm_mode in ((srv_a, pwm_pin, HOLD_PARK), (srv_b, pwmb_pin, 0)):
            device('set',
                   f'{SERVO}:{srv}:1={pin}',
                   f'{SERVO}:{srv}:2=50',
                   f'{SERVO}:{srv}:{SERVO_UNIT}={shared_unit}',
                   f'{SERVO}:{srv}:3=1000',
                   f'{SERVO}:{srv}:4=2000',
                   f'{SERVO}:{srv}:5=-1.0',
                   f'{SERVO}:{srv}:6=1.0',
                   f'{SERVO}:{srv}:7=-1.0',
                   f'{SERVO}:{srv}:8=1.0',
                   f'{SERVO}:{srv}:{SERVO_DISARM_MODE}={disarm_mode}',
                   f'{SERVO}:{srv}:11=0.0')
        device('set', '0:0:4=2000')
        device.reboot()

        disarmed_srv = _capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
        cha, chb = disarmed_srv.channels[0], disarmed_srv.channels[1]
        assert chb.overflow_count == 0 and chb.edges == 0 and chb.initial_level == 0 and chb.final_level == 0, chb
        highs_a = (cha.edges - cha.initial_level - cha.final_level) // 2
        park_us = (cha.high_sum_ticks / highs_a) * 1e6 / tick_hz
        assert abs(park_us - 1500.0) <= 3.0, park_us

        device('cmd-config', 0, 0, f'{SERVO}:{srv_a}:512', f'{SERVO}:{srv_b}:512')
        device('arm')
        try:
            device('cmd-send', 0, 0, '-1.0', '1.0')
            both = _capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
            cha2, chb2 = both.channels[0], both.channels[1]
            ha2 = (cha2.edges - cha2.initial_level - cha2.final_level) // 2
            hb2 = (chb2.edges - chb2.initial_level - chb2.final_level) // 2
            us_a2 = (cha2.high_sum_ticks / ha2) * 1e6 / tick_hz
            us_b2 = (chb2.high_sum_ticks / hb2) * 1e6 / tick_hz
            assert abs(us_a2 - 1000.0) <= 3.0 and abs(us_b2 - 2000.0) <= 3.0, (us_a2, us_b2)

            device('action', f'{SERVO}:{srv_b}:{ACTION_SERVO_RELEASE}')
            time.sleep(0.025)
            held = _capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        cha3, chb3 = held.channels[0], held.channels[1]
        assert chb3.overflow_count == 0 and chb3.edges == 0 and chb3.initial_level == 0 and chb3.final_level == 0, chb3
        ha3 = (cha3.edges - cha3.initial_level - cha3.final_level) // 2
        assert ha3 >= 5, cha3
        us_a3 = (cha3.high_sum_ticks / ha3) * 1e6 / tick_hz
        assert abs(us_a3 - 1000.0) <= 3.0, us_a3

    evidence.metric('shared_timer', {
        'pwm_a_duty': duty_a,
        'pwm_b_duty': duty_b,
        'disarmed_park_us': park_us,
        'released_sibling_us': us_a3,
    })


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-REVERSAL',),
)
def test_h723_fixture_reversal(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'h723_rev_fb'), (PWM_DIR, 'h723_rev_pwm'), (PID, 'h723_rev_pid')]
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    pwm_unit = h723_pins.pwm_timer(pwm_pin)
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb = device('add', MOCK_FB, 'h723_rev_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'h723_rev_pwm', 0)['instance']
        pid = device('add', PID, 'h723_rev_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={pwm_pin}',
               f'{PWM_DIR}:{pwm}:2={dir_pin}',
               f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={pwm_unit}',
               f'{PWM_DIR}:{pwm}:5={SAFETY_PWM_HZ}')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '5:0:1=1000', '0:0:4=1000')
        device.reboot()

        c = _open_h723_cdc_client(inv.main.protocol)
        try:
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            c.request(1, 2)
            _h723_status(c)
            cs = fixture.client.capture_start(H723_PWM_DIR_MASK, stream_bulk=True)
            counter = 0
            for duty in (0.5, -0.5, 0.5, -0.5):
                val = struct.unpack('<I', struct.pack('<f', duty))[0]
                c.proto.send_command(ch_id, command_group_payload(epoch, counter, (val,)))
                counter += 1
                _poll_bulk_for(fixture.client, 0.08)
            c.request(1, 3, msg_type=0x03)
            _poll_bulk_for(fixture.client, 0.05)
            fixture.client.capture_stop()
            c.request(5, 5, b'\x00')
        finally:
            c.serial.close()
            time.sleep(0.05)

        pwm_edges = fixture.client.drain_edges(H723_CAP_PWM)
        dir_edges = fixture.client.drain_edges(H723_CAP_DIR)
        rev = check_reversal_rule(
            pwm_edges,
            dir_edges,
            capture_tick_hz=tick_hz,
            min_zero_period_s=1.0 / SAFETY_PWM_HZ,
            initial_pwm_level=(cs.initial_levels >> H723_CAP_PWM) & 1,
            capture_start_tick=0,
            expected_pwm_hz=SAFETY_PWM_HZ,
        )
        assert rev['dir_transitions'] >= 3, rev
        evidence.metric('reversal', rev)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-DISARM',),
)
def test_h723_fixture_disarm(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'h723_dis_fb'), (PWM_DIR, 'h723_dis_pwm'), (PID, 'h723_dis_pid')]
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    pwm_unit = h723_pins.pwm_timer(pwm_pin)
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb = device('add', MOCK_FB, 'h723_dis_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'h723_dis_pwm', 0)['instance']
        pid = device('add', PID, 'h723_dis_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={pwm_pin}',
               f'{PWM_DIR}:{pwm}:2={dir_pin}',
               f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={pwm_unit}',
               f'{PWM_DIR}:{pwm}:5={SAFETY_PWM_HZ}')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '0:0:4=1000')
        device.reboot()

        c = _open_h723_cdc_client(inv.main.protocol)
        try:
            _, clk_sync = _ordered_h723_time_and_pico_clock(c, fixture.client, 0x4100)
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            c.request(1, 2)
            _h723_status(c)
            cs = fixture.client.capture_start(H723_CAP_PWM_MASK, stream_bulk=True)
            assert clk_sync.uptime_us <= cs.start_uptime_us
            val = struct.unpack('<I', struct.pack('<f', 0.5))[0]
            c.proto.send_command(ch_id, command_group_payload(epoch, 0, (val,)))
            _poll_bulk_for(fixture.client, 0.08)

            clk_before = fixture.client.get_clock()
            c.request(1, 3, msg_type=0x03)
            clk_after = fixture.client.get_clock()
            _poll_bulk_for(fixture.client, 0.30)
            stop = fixture.client.capture_stop()
            st_post = _h723_status(c, flush=True)
            assert st_post['arm_state'] == 0
            c.request(5, 5, b'\x00')
        finally:
            c.serial.close()
            time.sleep(0.05)

        edges = fixture.client.drain_edges(H723_CAP_PWM)
        assert edges and edges[-1].level == 0
        earliest = _us_to_capture_tick(clk_before.uptime_us, cs.start_uptime_us, tick_hz, margin_us=-50)
        latest = _us_to_capture_tick(clk_after.uptime_us, cs.start_uptime_us, tick_hz, margin_us=50)
        obs_end = _us_to_capture_tick(stop.stop_uptime_us, cs.start_uptime_us, tick_hz, margin_us=0)
        last_fall = edges[-1].tick64
        worst_lat_s = max(0, last_fall - earliest) / tick_hz
        best_lat_s = max(0, last_fall - latest) / tick_hz
        if best_lat_s <= 0.010 < worst_lat_s:
            pytest.fail(f'DISARM reply uncertainty straddles 10 ms limit ({best_lat_s*1e3:.3f}..{worst_lat_s*1e3:.3f} ms)')
        latency_s = check_disarm_to_safe(
            edges,
            disarm_reply_ticks=(earliest, latest),
            capture_start_tick=0,
            observation_end_tick=obs_end,
            capture_tick_hz=tick_hz,
            initial_level=(cs.initial_levels >> H723_CAP_PWM) & 1,
            max_latency_s=0.010,
            expected_pwm_hz=SAFETY_PWM_HZ,
        )
        evidence.metric('disarm_latency_s', latency_s)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-WATCHDOG',),
)
def test_h723_fixture_watchdog(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'h723_wdt_fb'), (PWM_DIR, 'h723_wdt_pwm'), (PID, 'h723_wdt_pid')]
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    pwm_unit = h723_pins.pwm_timer(pwm_pin)
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb = device('add', MOCK_FB, 'h723_wdt_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'h723_wdt_pwm', 0)['instance']
        pid = device('add', PID, 'h723_wdt_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={pwm_pin}',
               f'{PWM_DIR}:{pwm}:2={dir_pin}',
               f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={pwm_unit}',
               f'{PWM_DIR}:{pwm}:5={SAFETY_PWM_HZ}')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '0:0:4=100')
        device.reboot()

        c = _open_h723_cdc_client(inv.main.protocol)
        try:
            _, clk_sync = _ordered_h723_time_and_pico_clock(c, fixture.client, 0x4200)
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            cs = fixture.client.capture_start(H723_CAP_PWM_MASK, stream_bulk=True)
            assert clk_sync.uptime_us <= cs.start_uptime_us
            assert ((cs.initial_levels >> H723_CAP_PWM) & 1) == 0
            c.request(1, 2)
            _poll_bulk_for(fixture.client, 0.02)

            clk_before = fixture.client.get_clock()
            val = struct.unpack('<I', struct.pack('<f', 0.5))[0]
            c.proto.send_command(ch_id, command_group_payload(epoch, 0, (val,)))
            # The same CDC stream sees the command before this TIME_PING.
            # The following Pico sample closes the stimulus bracket.
            _, clk_after = _ordered_h723_time_and_pico_clock(c, fixture.client, 0x4201)

            _poll_bulk_for(fixture.client, 0.40)
            stop = fixture.client.capture_stop()
            st_post = _h723_status(c, flush=True)
            assert st_post['arm_state'] == 0 and st_post['last_disarm_reason'] == 2, st_post
            c.request(5, 5, b'\x00')
        finally:
            c.serial.close()
            time.sleep(0.05)

        edges = fixture.client.drain_edges(H723_CAP_PWM)
        stim_earliest = _us_to_capture_tick(clk_before.uptime_us, cs.start_uptime_us, tick_hz, margin_us=-50)
        stim_latest = _us_to_capture_tick(clk_after.uptime_us, cs.start_uptime_us, tick_hz, margin_us=50)
        shutdown_tick = stim_latest + int(0.115 * tick_hz)
        obs_end = _us_to_capture_tick(stop.stop_uptime_us, cs.start_uptime_us, tick_hz, margin_us=0)
        active_s, stray = measure_watchdog_active_window(
            edges,
            capture_tick_hz=tick_hz,
            capture_start_tick=0,
            stimulus_tick=stim_earliest,
            shutdown_tick=shutdown_tick,
            observation_end_tick=obs_end,
            expected_pwm_hz=SAFETY_PWM_HZ,
        )
        assert stray == 0, stray
        last_fall = edges[-1].tick64
        elapsed_min = (last_fall - stim_latest) / tick_hz
        elapsed_max = (last_fall - stim_earliest) / tick_hz
        assert 0.098 <= elapsed_min <= elapsed_max <= 0.115, (elapsed_min, elapsed_max)
        evidence.metric('watchdog_stimulus_to_safe_s', (elapsed_min, elapsed_max))
        evidence.metric('watchdog_active_s', active_s)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-ENCODER',),
)
def test_h723_fixture_encoder(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(QUAD, 'h723_enc')]
    enc_a = inv.fixture_pin_for('enc_a')
    enc_b = inv.fixture_pin_for('enc_b')
    enc_unit = h723_pins.encoder_timer(h723_pins.name(enc_a), h723_pins.name(enc_b))
    metrics = {}

    def read_count() -> int:
        return int(device('sub-stream', 0)['typed_values'][0])

    def hold_low() -> None:
        for p in H723_QUAD_PINS:
            fixture.client.gpio_config(p, GpioMode.OUTPUT, initial_level=0)
        assert fixture.client.gpio_read(H723_QUAD_PIN_MASK).levels_mask == 0

    def prepare_quad_start() -> None:
        hold_low()
        for p in H723_QUAD_PINS:
            fixture.client.gpio_config(p, GpioMode.INPUT_PULL_DOWN)
        assert fixture.client.gpio_read(H723_QUAD_PIN_MASK).levels_mask == 0

    with preserve_layout(device, info, snapshot, abort_capture=True), ExitStack() as cleanup:
        # LIFO cleanup stops PIO before touching either pin. A failure in
        # one action still leaves the other actions and layout restore to run.
        cleanup.callback(device, 'sub-clear', 0)
        for p in H723_QUAD_PINS:
            cleanup.callback(fixture.client.gpio_config, p, GpioMode.INPUT_HIZ)
        cleanup.enter_context(_fixture_signals(fixture.client))
        enc = device('add', QUAD, 'h723_enc', 0)['instance']
        device('set',
               f'{QUAD}:{enc}:1={enc_a}',
               f'{QUAD}:{enc}:2={enc_b}',
               f'{QUAD}:{enc}:3=false',
               f'{QUAD}:{enc}:8=100',
               f'{QUAD}:{enc}:{QUAD_UNIT}={enc_unit}')
        hold_low()
        device.reboot()
        device('sub-config', 0, 0, 1, f'{QUAD}:{enc}:258')

        def run_edges(edge_hz: int, direction: int, count: int, **quad_kw) -> int:
            prepare_quad_start()
            time.sleep(0.05)
            c0 = read_count()
            fixture.client.quad_start(edge_hz, dir=direction, edge_count=count, target_id=TARGET_H723, **quad_kw)
            st = _wait_quad_done(fixture.client)
            assert st.tx_underrun_count == 0, st
            time.sleep(0.05)
            c1 = read_count()
            stop = fixture.client.quad_stop()
            every = quad_kw.get('glitch_every_n', 0)
            assert stop.edges_emitted == count and stop.tx_underrun_count == 0, stop
            assert stop.glitches_emitted == (count // every if every else 0), stop
            hold_low()
            return c1 - c0

        def configure_filter(ns: int) -> None:
            device('set', f'{QUAD}:{enc}:8={ns}')
            device.reboot()
            device('sub-config', 0, 0, 1, f'{QUAD}:{enc}:258')

        # 16-bit TIM1 extension across int16 rollover (+70,000 and -70,000, multi_controller/D-157).
        d_pos = run_edges(100_000, 1, 70_000)
        assert d_pos == 70_000, d_pos
        d_neg = run_edges(100_000, -1, 70_000)
        assert d_neg == -70_000, d_neg
        d_500k = run_edges(500_000, 1, 100_000)
        assert d_500k == 100_000, d_500k

        device('set', f'{QUAD}:{enc}:7=true')
        d_inv = run_edges(100_000, 1, 4_000)
        assert d_inv == -4_000, d_inv
        device('set', f'{QUAD}:{enc}:7=false')

        # A 400 ns inversion in the middle of every 1 µs state chops A's
        # nominal 2 µs pulses into runs no longer than 600 ns. With A
        # filtered, B alone has zero net count. With the filter disabled,
        # the two changes of each inversion cancel and legal steps count.
        # 512 steps fit with all inserted words in one fixture DMA buffer.
        chopped = dict(glitch_width_ns=400, glitch_every_n=1, glitch_chan_mask=1)
        configure_filter(0)
        d_unfiltered = run_edges(1_000_000, 1, 512, **chopped)
        assert d_unfiltered == 512, d_unfiltered
        configure_filter(1000)
        d_clean = run_edges(1_000_000, 1, 512)
        assert d_clean == 512, d_clean
        d_filtered = run_edges(1_000_000, 1, 512, **chopped)
        assert d_filtered == 0, d_filtered
        d_gl = run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1)
        assert d_gl == 2_000, d_gl

        # A stationary burst checks fixture completion and that no position
        # offset remains. Its net count alone cannot measure the input filter.
        prepare_quad_start()
        time.sleep(0.02)
        c0 = read_count()
        fixture.client.quad_glitch(1, 400, 5000, 200, target_id=TARGET_H723)
        hold_low()
        time.sleep(0.02)
        burst_delta = read_count() - c0
        assert burst_delta == 0, burst_delta

        # The 10,000 ns request caps at ~3,733 ns of guaranteed rejection.
        # At 800 kHz the half-period is 2,506 ns; at 250 kHz it is 8,000 ns,
        # above the 4,266 ns guaranteed pass threshold.
        configure_filter(10000)
        diags = [e for e in device('diag-entries') if e['source'] == QUAD and e['code'] == 3 and e['instance'] == enc]
        assert len(diags) == 1 and diags[0]['count'] == 1, diags
        d_rej = run_edges(800_000, 1, 4_000)
        assert d_rej == 0, d_rej
        d_pass = run_edges(250_000, 1, 4_000)
        assert d_pass == 4_000, d_pass

        metrics = {
            'pos_70k': d_pos,
            'neg_70k': d_neg,
            'pos_500k_100k': d_500k,
            'invert_4k': d_inv,
            'chopped_unfiltered': d_unfiltered,
            'clean_1000ns_filter': d_clean,
            'chopped_1000ns_filter': d_filtered,
            'glitch_1000ns_stream': d_gl,
            'glitch_1000ns_burst_delta': burst_delta,
            'glitch_capped_count': diags[0]['count'],
            'glitch_10000ns_800k': d_rej,
            'glitch_10000ns_250k': d_pass,
        }

    evidence.metric('encoder', metrics)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-CROSS-CLOCK',),
)
def test_h723_fixture_cross_clock(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [
        (MOCK_FB, 'h723_clk_fb'),
        (PWM_DIR, 'h723_clk_pwm'),
        (PID, 'h723_clk_pid'),
        (SERVO, 'h723_clk_srv'),
    ]
    pwm_pin = inv.fixture_pin_for('pwm')
    dir_pin = inv.fixture_pin_for('dir')
    servo_pin = inv.fixture_pin_for('servo')
    pwm_unit = h723_pins.pwm_timer(pwm_pin)
    preferred = 15 if any(t == 15 for t, _ in h723_pins.timers(servo_pin)) else None
    servo_unit = _servo_pin_and_timer(servo_pin, preferred)
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True), _fixture_signals(fixture.client):
        fb = device('add', MOCK_FB, 'h723_clk_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'h723_clk_pwm', 0)['instance']
        pid = device('add', PID, 'h723_clk_pid', 0)['instance']
        srv = device('add', SERVO, 'h723_clk_srv', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={pwm_pin}',
               f'{PWM_DIR}:{pwm}:2={dir_pin}',
               f'{PWM_DIR}:{pwm}:{PWM_DIR_UNIT}={pwm_unit}',
               f'{PWM_DIR}:{pwm}:5=25000')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set',
               f'{SERVO}:{srv}:1={servo_pin}',
               f'{SERVO}:{srv}:2=50',
               f'{SERVO}:{srv}:{SERVO_UNIT}={servo_unit}')
        device('set', '0:0:4=2000')
        device.reboot()
        device('set',
               f'{SERVO}:{srv}:3=1000',
               f'{SERVO}:{srv}:4=2000',
               f'{SERVO}:{srv}:5=-1.0',
               f'{SERVO}:{srv}:6=1.0',
               f'{SERVO}:{srv}:7=-1.0',
               f'{SERVO}:{srv}:8=1.0')
        device('cmd-config', 0, 0, f'{PID}:{pid}:514', f'{SERVO}:{srv}:512')
        device('arm')
        try:
            device('cmd-send', 0, 0, '0.5', '0.0')
            stop = _capture_window(fixture.client, H723_CROSS_CLOCK_MASK, 0.35)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        ch_pwm, ch_srv = stop.channels[0], stop.channels[1]
        assert ch_pwm.chan == H723_CAP_PWM and ch_srv.chan == H723_CAP_SERVO
        assert ch_pwm.overflow_count == 0 and ch_srv.overflow_count == 0, stop
        pwm_hz = ch_pwm.avg_freq_hz(tick_hz)
        srv_hz = ch_srv.avg_freq_hz(tick_hz)
        highs = (ch_srv.edges - ch_srv.initial_level - ch_srv.final_level) // 2
        srv_us = (ch_srv.high_sum_ticks / highs) * 1e6 / tick_hz
        assert pwm_hz is not None and abs(pwm_hz - 25000.0) / 25000.0 <= 0.002, pwm_hz
        assert srv_hz is not None and abs(srv_hz - 50.0) / 50.0 <= 0.002, srv_hz
        assert abs(srv_us - 1500.0) <= 1.0, srv_us

        c = _open_h723_cdc_client(inv.main.protocol)
        try:
            start, pico_start = _bracket_h723_clock(c, fixture.client, 0x4300)
            time.sleep(60.5)
            c.proto.reset_input()
            end, pico_end = _bracket_h723_clock(c, fixture.client, 0x4301)
        finally:
            c.serial.close()
            time.sleep(0.05)

    clk_cmp = verify_host_clock(pico_start, pico_end, min_window_s=60.0, max_rel_err=0.005)
    h723_cmp = verify_bracketed_clock(start, end, min_window_s=60.0, max_rel_err=0.005)
    evidence.metric('cross_clock', {
        'pwm_hz': pwm_hz,
        'servo_hz': srv_hz,
        'servo_us': srv_us,
        'h723_clock_brackets_us': (start, end),
        'h723_clock': h723_cmp,
        'host_clock': clk_cmp,
    })
