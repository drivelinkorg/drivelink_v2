"""The measured shared-timer force case for the H723."""
from __future__ import annotations

import time

import pytest

from bench import preflight, preserve_layout
from hil import _fixture_checks as checks
from hil._fixture_checks import HOLD_PARK, MOCK_FB, PID, PWM_DIR, PWM_DIR_UNIT, SERVO, SERVO_DISARM_MODE
from hil.test_fixture import measured_board as measured_board

SERVO_UNIT = 14
ACTION_SERVO_RELEASE = 768


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture', 'shared-timers'),
    image='normal',
    targets=('bench',),
    checklist=('M10B-SHARED-FORCE',),
)
def test_h723_fixture_shared_timer(device, fixture, bench, measured_board, evidence):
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
