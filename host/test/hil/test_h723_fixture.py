"""Measured RP2350 Fixture Protocol v4 HIL tests on the WeAct MiniSTM32H723 (M10b)."""
from __future__ import annotations

from contextlib import ExitStack, contextmanager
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
    verify_bracketed_clock,
    verify_host_clock,
)
from hil import _fixture_checks as checks
from hil._fixture_checks import HOLD_PARK, MOCK_FB, PID, PWM_DIR, PWM_DIR_UNIT, QUAD, SERVO, SERVO_DISARM_MODE

if TYPE_CHECKING:
    from smoke_core_firmware import Client

SERVO_UNIT = 14
ACTION_SERVO_RELEASE = 768
H723_SHARED_PWM_MASK = 1 << H723_CAP_PWM | 1 << H723_CAP_PWMB
H723_QUAD_PINS = (14, 15)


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


def _open_h723_cdc_client(port_spec, timeout_s: float = 15.0) -> Client:
    from smoke_h723_cdc import open_cdc

    port = wait_until(lambda: port_spec.resolve(), 'H723 USB CDC protocol port', timeout=timeout_s)
    ser = open_cdc(port, retry_s=3.0)
    client = checks.protocol_client(ser)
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


def _bracket_h723_clock(client: Client, fix, ident: int):
    """Bracket the H723 TIME_PING TX timestamp with Pico uptimes."""
    before = fix.get_clock()
    (_, tx_us), after = checks.ordered_time_and_pico_clock(client, fix, ident)
    return (before.uptime_us, tx_us, after.uptime_us), before


def _board(bench, fixture) -> checks.Board:
    inv = bench.inventory
    assert inv is not None
    pwm_pin, servo_pin = inv.fixture_pin_for('pwm'), inv.fixture_pin_for('servo')
    # PA3 reaches TIM2 and advanced/MOE TIM15; prefer TIM15 when available so MOE (multi_controller/D-158) is covered.
    preferred = 15 if any(t == 15 for t, _ in h723_pins.timers(servo_pin)) else None
    return checks.Board(
        open_client=lambda: _open_h723_cdc_client(inv.main.protocol),
        pwm_chan=H723_CAP_PWM,
        dir_chan=H723_CAP_DIR,
        servo_chan=H723_CAP_SERVO,
        pwm_pins=(pwm_pin, inv.fixture_pin_for('dir')),
        pwm_unit=h723_pins.pwm_timer(pwm_pin),
        servo_pin=servo_pin,
        servo_units=(f'{SERVO_UNIT}={h723_pins.timer_for(servo_pin, preferred=preferred)}',),
        cadence_hz=checks.SAFETY_PWM_HZ,
        signals=lambda: _fixture_signals(fixture.client),
    )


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
    checks.check_self_qualification(qual)
    assert len(qual.pwm) == 4 and len(qual.quad) == 2, qual.to_dict()


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-PWM',),
)
def test_h723_fixture_pwm(device, fixture, bench, evidence):
    # Absolute duty tolerance (one percentage point) covers capture
    # quantization even at 100 kHz (300 Pico ticks per period).
    evidence.metric('pwm_sweep', checks.measure_pwm_sweep(
        device, fixture, _board(bench, fixture), ('h723_pwm_fb', 'h723_pwm', 'h723_pwm_pid'),
        tol_duty=lambda _freq: 0.01))


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-SERVO',),
)
def test_h723_fixture_servo(device, fixture, bench, evidence):
    evidence.metric('servo_sweep', checks.measure_servo_sweep(device, fixture, _board(bench, fixture), 'h723_servo'))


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

        disarmed = checks.capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.08)
        assert [c.chan for c in disarmed.channels] == [H723_CAP_PWM, H723_CAP_PWMB]
        assert all(c.edges == 0 and c.initial_level == 0 and c.final_level == 0 for c in disarmed.channels), disarmed

        device('cmd-config', 0, 0, f'{PID}:{pid_a}:514', f'{PID}:{pid_b}:514')
        device('arm')
        try:
            device('cmd-send', 0, 0, '0.25', '0.75')
            armed = checks.capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.12)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        ch_a, ch_b = armed.channels[0], armed.channels[1]
        _, duty_a = checks.check_pwm(ch_a, tick_hz, hz=20000, duty=0.25, tol_duty=0.01)
        _, duty_b = checks.check_pwm(ch_b, tick_hz, hz=20000, duty=0.75, tol_duty=0.01)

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
                   *checks.servo_range(srv),
                   f'{SERVO}:{srv}:{SERVO_DISARM_MODE}={disarm_mode}',
                   f'{SERVO}:{srv}:11=0.0')
        device('set', '0:0:4=2000')
        device.reboot()

        disarmed_srv = checks.capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
        cha, chb = disarmed_srv.channels[0], disarmed_srv.channels[1]
        assert checks.is_low(chb), chb
        park_us = checks.servo_pulse(cha, tick_hz).mean_us
        assert abs(park_us - 1500.0) <= 3.0, park_us

        device('cmd-config', 0, 0, f'{SERVO}:{srv_a}:512', f'{SERVO}:{srv_b}:512')
        device('arm')
        try:
            device('cmd-send', 0, 0, '-1.0', '1.0')
            both = checks.capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
            us_a2, us_b2 = (checks.servo_pulse(ch, tick_hz).mean_us for ch in both.channels[:2])
            assert abs(us_a2 - 1000.0) <= 3.0 and abs(us_b2 - 2000.0) <= 3.0, (us_a2, us_b2)

            device('action', f'{SERVO}:{srv_b}:{ACTION_SERVO_RELEASE}')
            time.sleep(0.025)
            held = checks.capture_window(fixture.client, H723_SHARED_PWM_MASK, 0.25)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        cha3, chb3 = held.channels[0], held.channels[1]
        assert checks.is_low(chb3), chb3
        released = checks.servo_pulse(cha3, tick_hz)
        assert released.count >= 5, cha3
        us_a3 = released.mean_us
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
    evidence.metric('reversal', checks.measure_reversal(
        device, fixture, _board(bench, fixture), ('h723_rev_fb', 'h723_rev_pwm', 'h723_rev_pid')))


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-DISARM',),
)
def test_h723_fixture_disarm(device, fixture, bench, evidence):
    evidence.metric('disarm_latency_s', checks.measure_disarm_latency(
        device, fixture, _board(bench, fixture), ('h723_dis_fb', 'h723_dis_pwm', 'h723_dis_pid')))


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    boards=('h723',),
    checklist=('M10B-WATCHDOG',),
)
def test_h723_fixture_watchdog(device, fixture, bench, evidence):
    def clock_after(client: Client):
        # The same CDC stream sees the command before this TIME_PING.
        # The following Pico sample closes the stimulus bracket.
        return checks.ordered_time_and_pico_clock(client, fixture.client, 0x4201)[1]

    run = checks.measure_watchdog(device, fixture, _board(bench, fixture),
                                  ('h723_wdt_fb', 'h723_wdt_pwm', 'h723_wdt_pid'), clock_after)
    last_fall, tick_hz = run.edges[-1].tick64, fixture.hello.capture_tick_hz
    elapsed_min = (last_fall - run.stimulus.latest) / tick_hz
    elapsed_max = (last_fall - run.stimulus.earliest) / tick_hz
    assert 0.098 <= elapsed_min <= elapsed_max <= 0.115, (elapsed_min, elapsed_max)
    evidence.metric('watchdog_stimulus_to_safe_s', (elapsed_min, elapsed_max))
    evidence.metric('watchdog_active_s', run.active_s)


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
    rig = checks.EncoderRig(device, fixture.client, H723_QUAD_PINS, TARGET_H723)

    with preserve_layout(device, info, snapshot, abort_capture=True), ExitStack() as cleanup:
        # LIFO cleanup stops PIO before touching either pin. A failure in
        # one action still leaves the other actions and layout restore to run.
        cleanup.callback(device, 'sub-clear', 0)
        for p in H723_QUAD_PINS:
            cleanup.callback(fixture.client.gpio_config, p, GpioMode.INPUT_HIZ)
        cleanup.enter_context(_fixture_signals(fixture.client))
        enc = rig.add('h723_enc', enc_a, enc_b, enc_unit)

        # 16-bit TIM1 extension across int16 rollover (+70,000 and -70,000, multi_controller/D-157).
        metrics = rig.check_counting()

        # A 400 ns inversion in the middle of every 1 µs state chops A's
        # nominal 2 µs pulses into runs no longer than 600 ns. With A
        # filtered, B alone has zero net count. With the filter disabled,
        # the two changes of each inversion cancel and legal steps count.
        # 512 steps fit with all inserted words in one fixture DMA buffer.
        chopped = dict(glitch_width_ns=400, glitch_every_n=1, glitch_chan_mask=1)
        rig.set_filter(0)
        d_unfiltered = rig.run_edges(1_000_000, 1, 512, **chopped)
        assert d_unfiltered == 512, d_unfiltered
        rig.set_filter(1000)
        d_clean = rig.run_edges(1_000_000, 1, 512)
        assert d_clean == 512, d_clean
        d_filtered = rig.run_edges(1_000_000, 1, 512, **chopped)
        assert d_filtered == 0, d_filtered
        d_gl = rig.run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1)
        assert d_gl == 2_000, d_gl

        # A stationary burst checks fixture completion and that no position
        # offset remains. Its net count alone cannot measure the input filter.
        _, burst_delta = rig.burst()
        assert burst_delta == 0, burst_delta

        # The 10,000 ns request caps at ~3,733 ns of guaranteed rejection.
        # At 800 kHz the half-period is 2,506 ns; at 250 kHz it is 8,000 ns,
        # above the 4,266 ns guaranteed pass threshold.
        rig.set_filter(10000)
        diags = [e for e in device('diag-entries') if e['source'] == QUAD and e['code'] == 3 and e['instance'] == enc]
        assert len(diags) == 1 and diags[0]['count'] == 1, diags
        d_rej = rig.run_edges(800_000, 1, 4_000)
        assert d_rej == 0, d_rej
        d_pass = rig.run_edges(250_000, 1, 4_000)
        assert d_pass == 4_000, d_pass

        metrics |= {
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
    board = _board(bench, fixture)
    labels = ('h723_clk_fb', 'h723_clk_pwm', 'h723_clk_pid', 'h723_clk_srv')
    with checks.cross_clock_signals(device, fixture, board, labels) as metrics:
        with checks.client_session(board) as client:
            start, pico_start = _bracket_h723_clock(client, fixture.client, 0x4300)
            time.sleep(60.5)
            client.proto.reset_input()
            end, pico_end = _bracket_h723_clock(client, fixture.client, 0x4301)

    clk_cmp = verify_host_clock(pico_start, pico_end, min_window_s=60.0, max_rel_err=0.005)
    h723_cmp = verify_bracketed_clock(start, end, min_window_s=60.0, max_rel_err=0.005)
    evidence.metric('cross_clock', {
        **metrics,
        'h723_clock_brackets_us': (start, end),
        'h723_clock': h723_cmp,
        'host_clock': clk_cmp,
    })
