"""Measured output, encoder, clock and recovery tests with the RP2350 fixture."""
from __future__ import annotations

from contextlib import ExitStack, nullcontext
from functools import partial
import time

import pytest

from bench import preflight, preserve_layout
from bench.fixture import GpioMode, ResetAction, open_fixture_for_reset
from bench.measured_fixture import stop_signals_on_exit
from hil import _fixture_checks as checks
from hil._fixture_checks import HOLD_PARK, MOCK_FB, PID, PWM_DIR, PWM_DIR_UNIT, QUAD, SERVO, SERVO_DISARM_MODE

SERVO_UNIT = 14
ACTION_SERVO_RELEASE = 768


@pytest.fixture
def measured_board(bench, fixture):
    inv = bench.inventory
    assert inv is not None
    adapter = bench.board
    profile = adapter.fixture_profile
    pwm_pin = inv.fixture_pin_for('pwm')
    servo_pin = inv.fixture_pin_for('servo')
    return checks.Board(
        open_client=lambda: adapter.fixture_client(inv, bench.protocol_port),
        pwm_chan=profile.pwm_chan,
        dir_chan=profile.dir_chan,
        servo_chan=profile.servo_chan,
        pwm_pins=(pwm_pin, inv.fixture_pin_for('dir')),
        pwm_unit=adapter.module_units('actuator.pwm_dir', {'pwm_pin': pwm_pin})['unit'],
        servo_pin=servo_pin,
        servo_units=adapter.fixture_servo_units(servo_pin),
        cadence_hz=profile.safety_cadence_hz,
        signals=partial(stop_signals_on_exit, fixture.client) if profile.stop_signals else nullcontext,
    )


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-PICO',),
)
def test_fixture_self_qualification(fixture, bench, evidence):
    qual = fixture.client.self_qual()
    profile = bench.board.fixture_profile
    if profile.full_self_qualification:
        evidence.metric('hello', fixture.hello.to_dict())
    evidence.metric('self_qual', qual.to_dict())
    checks.check_self_qualification(qual)
    if profile.full_self_qualification:
        assert len(qual.pwm) == 4 and len(qual.quad) == 2, qual.to_dict()


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-PWM',),
)
def test_fixture_pwm(device, fixture, bench, measured_board, evidence):
    profile = bench.board.fixture_profile
    evidence.metric('pwm_sweep', checks.measure_pwm_sweep(
        device, fixture, measured_board, ('fix_pwm_fb', 'fix_pwm', 'fix_pwm_pid'),
        tol_duty=profile.pwm_duty_tolerance))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-SERVO',),
)
def test_fixture_servo(device, fixture, measured_board, evidence):
    evidence.metric('servo_sweep', checks.measure_servo_sweep(device, fixture, measured_board, 'fix_servo'))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture', 'shared-timers'),
    image='normal',
    targets=('bench',),
    checklist=('M10B-SHARED-FORCE',),
)
def test_fixture_shared_timer(device, fixture, bench, measured_board, evidence):
    """Shared-timer measurement (multi_controller/D-67): two PWM outputs on TIM4 output distinct duties
    simultaneously, and on two servos sharing TIM4 one releases via masked CCMRx force while
    the sibling keeps pulsing."""
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    pwm_pin, dir_pin = measured_board.pwm_pins
    pwmb_pin = inv.fixture_pin_for('pwm_b')
    dir_b_pin = inv.pin_for('dir_b')
    shared_unit = measured_board.pwm_unit
    assert bench.board.module_units('actuator.pwm_dir', {'pwm_pin': pwmb_pin})['unit'] == shared_unit
    pwm_chan = measured_board.pwm_chan
    pwmb_chan = bench.board.fixture_profile.extra_pwm_chan
    assert pwmb_chan is not None
    shared_mask = (1 << pwm_chan) | (1 << pwmb_chan)
    tick_hz = fixture.hello.capture_tick_hz

    snapshot.temporary = [
        (MOCK_FB, 'sh_fb_a'),
        (MOCK_FB, 'sh_fb_b'),
        (PWM_DIR, 'sh_pwm_a'),
        (PWM_DIR, 'sh_pwm_b'),
        (PID, 'sh_pid_a'),
        (PID, 'sh_pid_b'),
    ]
    with preserve_layout(device, info, snapshot, abort_capture=True), measured_board.signals():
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

        disarmed = checks.capture_window(fixture.client, shared_mask, 0.08)
        assert [c.chan for c in disarmed.channels] == [pwm_chan, pwmb_chan]
        assert all(c.edges == 0 and c.initial_level == 0 and c.final_level == 0 for c in disarmed.channels), disarmed

        device('cmd-config', 0, 0, f'{PID}:{pid_a}:514', f'{PID}:{pid_b}:514')
        device('arm')
        try:
            device('cmd-send', 0, 0, '0.25', '0.75')
            armed = checks.capture_window(fixture.client, shared_mask, 0.12)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        ch_a, ch_b = armed.channels[0], armed.channels[1]
        _, duty_a = checks.check_pwm(ch_a, tick_hz, hz=20000, duty=0.25, tol_duty=0.01)
        _, duty_b = checks.check_pwm(ch_b, tick_hz, hz=20000, duty=0.75, tol_duty=0.01)

    # Now share TIM4 between two servos so one channel releases via masked CCMRx force while the other holds active.
    snapshot.temporary = [(SERVO, 'sh_srv_a'), (SERVO, 'sh_srv_b')]
    with preserve_layout(device, info, snapshot, abort_capture=True), measured_board.signals():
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

        disarmed_srv = checks.capture_window(fixture.client, shared_mask, 0.25)
        cha, chb = disarmed_srv.channels[0], disarmed_srv.channels[1]
        assert checks.is_low(chb), chb
        park_us = checks.servo_pulse(cha, tick_hz).mean_us
        assert abs(park_us - 1500.0) <= 3.0, park_us

        device('cmd-config', 0, 0, f'{SERVO}:{srv_a}:512', f'{SERVO}:{srv_b}:512')
        device('arm')
        try:
            device('cmd-send', 0, 0, '-1.0', '1.0')
            both = checks.capture_window(fixture.client, shared_mask, 0.25)
            us_a2, us_b2 = (checks.servo_pulse(ch, tick_hz).mean_us for ch in both.channels[:2])
            assert abs(us_a2 - 1000.0) <= 3.0 and abs(us_b2 - 2000.0) <= 3.0, (us_a2, us_b2)

            device('action', f'{SERVO}:{srv_b}:{ACTION_SERVO_RELEASE}')
            time.sleep(0.025)
            held = checks.capture_window(fixture.client, shared_mask, 0.25)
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
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-REVERSAL',),
)
def test_fixture_reversal(device, fixture, measured_board, evidence):
    checks.measure_reversal(device, fixture, measured_board, ('fix_rev_fb', 'fix_rev_pwm', 'fix_rev_pid'),
                            evidence)


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-DISARM',),
)
def test_fixture_disarm(device, fixture, measured_board, evidence):
    checks.measure_disarm_latency(device, fixture, measured_board, ('fix_dis_fb', 'fix_dis_pwm', 'fix_dis_pid'),
                                  evidence)


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-WATCHDOG',),
)
def test_fixture_watchdog(device, fixture, bench, measured_board, evidence):
    ordered = bench.board.fixture_profile.compare_target_clock

    def clock_after(client):
        if ordered:
            # A TIME_PING on the same link makes the last command precede this clock reading.
            return checks.ordered_time_and_pico_clock(client, fixture.client, 0x4201)[1]
        return fixture.client.get_clock()

    run = checks.measure_watchdog(device, fixture, measured_board, ('fix_wdt_fb', 'fix_wdt_pwm', 'fix_wdt_pid'),
                                  evidence, clock_after)
    tick_hz = fixture.hello.capture_tick_hz
    if ordered:
        last_fall = run.edges[-1].tick64
        elapsed_min = (last_fall - run.stimulus.latest) / tick_hz
        elapsed_max = (last_fall - run.stimulus.earliest) / tick_hz
        evidence.metric('watchdog_stimulus_to_safe_s', (elapsed_min, elapsed_max))
        assert 0.098 <= elapsed_min <= elapsed_max <= 0.115, (elapsed_min, elapsed_max)
    else:
        elapsed_max = run.active_s
        bracket_s = (run.stimulus.latest - run.stimulus.earliest) / tick_hz
        if abs(elapsed_max - 0.098) < bracket_s or abs(elapsed_max - 0.115) < bracket_s:
            pytest.fail(f'watchdog bracket uncertainty {bracket_s*1e3:.3f} ms straddles limit at {elapsed_max*1e3:.3f} ms')
        assert 0.098 <= elapsed_max <= 0.115, elapsed_max


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-ENCODER',),
)
def test_fixture_encoder(device, fixture, bench, measured_board, evidence):
    inv = bench.inventory
    assert inv is not None
    profile = bench.board.fixture_profile
    info, snapshot = preflight(device)
    snapshot.temporary = [(QUAD, 'fix_enc')]
    enc_a, enc_b = inv.fixture_pin_for('enc_a'), inv.fixture_pin_for('enc_b')
    unit = bench.board.module_units('feedback.quadrature', {'pin_a': enc_a, 'pin_b': enc_b})['unit']
    rig = checks.EncoderRig(device, fixture.client, profile.quad_pins, profile.quad_target)

    with preserve_layout(device, info, snapshot, abort_capture=True), ExitStack() as cleanup:
        cleanup.callback(device, 'sub-clear', 0)
        for pin in reversed(profile.quad_pins):
            cleanup.callback(fixture.client.gpio_config, pin, GpioMode.INPUT_HIZ)
        cleanup.enter_context(measured_board.signals())
        rig.add('fix_enc', enc_a, enc_b, unit)
        evidence.metric('encoder', checks.measure_encoder(rig, profile))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('HIL-FIXTURE-CROSS-CLOCK',),
)
def test_fixture_cross_clock(device, fixture, bench, measured_board, evidence):
    labels = ('fix_clk_fb', 'fix_clk_pwm', 'fix_clk_pid', 'fix_clk_srv')
    evidence.metric('cross_clock', checks.measure_cross_clock(
        device, fixture, measured_board, labels, compare_target=bench.board.fixture_profile.compare_target_clock))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture', 'fixture-stall-reset'),
    image='bench',
    targets=('bench',),
    checklist=('C2B-RESET',),
)
def test_fixture_stall_recovery(device, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    reasons = inv.fixture_qualification_reasons()
    assert not reasons, reasons

    pre_info = device('info')
    assert pre_info['device_id'].lower() == inv.main.device_id
    pre_ota = device('ota-status')
    pre_status = device('status')
    assert pre_status['arm_state'] == 0
    if pre_status['timestamp_us'] < 5_000_000:
        time.sleep((5_000_000 - pre_status['timestamp_us']) / 1_000_000.0 + 0.1)
        pre_status = device('status')
    pre_uptime_us = pre_status['timestamp_us']
    assert pre_uptime_us >= 5_000_000, pre_uptime_us

    # Intentional stall shorter than the 5 s task watchdog so the single EN pulse recovers it.
    device('bench-stall', 0, 3000)
    with open_fixture_for_reset(inv, 'main') as fix:
        rst = fix.reset_target(inv.fixture.reset_target_for('main'), ResetAction.PULSE_RESET, pulse_ms=50)
        assert rst.lines_state == 0, rst

    post_info = device.connect(timeout=15)
    assert post_info['device_id'].lower() == inv.main.device_id
    post_status = device('status')
    post_diag = device('diag-info')
    post_ota = device('ota-status')
    post_crash = device('crash-record')
    assert post_status['timestamp_us'] < pre_uptime_us, (pre_uptime_us, post_status['timestamp_us'])
    assert post_diag['reset_reason'] == 1, post_diag
    assert post_crash['reset_reason'] == 1, post_crash
    assert post_crash['kind'] == 0, post_crash
    assert post_ota['running_slot'] == pre_ota['running_slot']
    assert post_ota['elf_sha256'] == pre_ota['elf_sha256']
    assert post_status['arm_state'] == 0
    evidence.metric('stall_recovery', {
        'pre_uptime_us': pre_uptime_us,
        'post_uptime_us': post_status['timestamp_us'],
        'reset_reason': post_diag['reset_reason'],
        'crash_kind': post_crash['kind'],
    })
