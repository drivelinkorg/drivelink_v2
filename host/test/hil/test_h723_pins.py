"""Bare pin cases on the WeAct H723 (M10a, multi_controller/D-159): the STM32 TIM backends on
declared-unconnected header pins, checked through the device's own signals.
Nothing is measured on the pins; the fixture harness does that in M10b.

The roles name STM32 pins in [boards.<h723>.harness.roles]; the timer of each
comes from bench.h723_pins. The board must be unloaded and disarmed with the
drive supply off. Every case restores the original layout and settings.
"""
import argparse
import math
import time

import pytest

from bench import h723_pins, preflight, preserve_layout
import motor_smoke
from motor_smoke import (DETAIL_INVALID_UNIT, DETAIL_UNIT_BUSY, MOTOR_RESTORED, PWM_DIR, PWM_DIR_UNIT, QUAD,
                         QUAD_UNIT, RESULT_INVALID_ARGUMENT, Groups, set_rates)

SERVO = 0x23
SERVO_UNIT, SERVO_DISARM_MODE, HOLD_PARK = 14, 10, 1
DETAIL_FREQUENCY_CONFLICT = 73
LOOP_RATE = 1000
# Default servo calibration: 1000-2000 us over -pi/2..pi/2.
PARK_US = 1500.0


def servo_pulse_us(position):
    return PARK_US + position / (math.pi / 2) * 500.0


@pytest.mark.hil(targets=('bench',), boards=('h723',), drives=('pwm', 'dir', 'enc_a', 'enc_b'),
                 checklist=('HIL-H723-MOTOR',))
def test_h723_motor_no_motor(device, bench, evidence):
    """motor_smoke's no-motor run on the H723: the modules start on timer pins, the force
    follows arm, disarm and the watchdog, the duty cap holds and the pulled-up count stays 0."""
    inv = bench.inventory
    pins = {role: inv.pin_for(role) for role in ('pwm', 'dir', 'enc_a', 'enc_b')}
    args = argparse.Namespace(
        modules='real', no_motor=True, pool_check=False, freq_check=False, pwm_freq=None, glitch_ns=None,
        confirm_first_run=False, pwm_pin=pins['pwm'], dir_pin=pins['dir'], enc_a=pins['enc_a'],
        enc_b=pins['enc_b'], pwm_unit=h723_pins.pwm_timer(pins['pwm']),
        quad_unit=h723_pins.encoder_timer(h723_pins.name(pins['enc_a']), h723_pins.name(pins['enc_b'])),
        cpr=1440.0, gear=1.0, invert_motor=False, invert_encoder=False, no_pullup=False, duty_cap=0.2,
        probe_duty=0.1, velocity_limit=4.0, vel_kp=0.02, vel_ki=0.1, pos_kp=2.0, pos_ki=0.0,
        velocity_target=2.0, velocity_tolerance=0.5, position_step=1.0, position_tolerance=0.15,
        loop_rate=LOOP_RATE, stall=False, stall_ms=2000, stack_wait=0.0,
        report=str(evidence.path('motor_no_motor.json')))
    motor_smoke.run_real(bench.cli_path, None, args, cli=device)


@pytest.mark.hil(targets=('bench',), boards=('h723',),
                 drives=('pwm', 'dir', 'pwm_b', 'dir_b', 'servo', 'enc_a', 'enc_b',
                         'pwm_freq', 'pwm_busy', 'pwm_reserved'),
                 checklist=('HIL-H723-SHARED',))
def test_h723_shared_timer(device, bench, evidence):
    """Two PWM+DIR outputs on one timer, a servo on an advanced timer (MOE, multi_controller/D-158) and an
    encoder start together; both outputs report forced while disarmed and released when
    armed, and forced again at DISARM. These are the modules' own signals: that one
    channel's force leaves the other's output mode alone (multi_controller/D-67) is covered by the native
    register test here and measured on the pins in M10b. SET refuses another frequency on
    the shared timer, a PWM on the encoder's timer and the reserved TIM5."""
    inv = bench.inventory
    pin = {role: inv.pin_for(role) for role in ('pwm', 'dir', 'pwm_b', 'dir_b', 'servo', 'enc_a', 'enc_b',
                                                'pwm_freq', 'pwm_busy', 'pwm_reserved')}
    shared = h723_pins.pwm_timer(pin['pwm'])
    servo_timer = h723_pins.pwm_timer(pin['servo'])
    encoder = h723_pins.encoder_timer(h723_pins.name(pin['enc_a']), h723_pins.name(pin['enc_b']))
    assert h723_pins.pwm_timer(pin['pwm_b']) == shared, 'pwm and pwm_b must share a timer'
    assert h723_pins.pwm_timer(pin['pwm_freq']) == shared, 'pwm_freq must be on the shared timer'
    # Several pins reach one channel (PA0 and PA5 are both TIM2 CH1): the outputs and the
    # frequency probe need their own, or SET refuses with ChannelConflict instead.
    channels = [{ch for t, ch in h723_pins.timers(pin[role]) if t == shared} for role in ('pwm', 'pwm_b', 'pwm_freq')]
    assert all(len(found) == 1 for found in channels) and len(set.union(*channels)) == 3, \
        'pwm, pwm_b and pwm_freq must be on different channels of the shared timer'
    assert encoder in {t for t, _ in h723_pins.timers(pin['pwm_busy'])}, 'pwm_busy must reach the encoder timer'
    assert 5 in {t for t, _ in h723_pins.timers(pin['pwm_reserved'], reserved=True)}, 'pwm_reserved must reach TIM5'

    info, snapshot = preflight(device)
    snapshot.temporary = [(PWM_DIR, 'shared_a'), (PWM_DIR, 'shared_b'), (SERVO, 'servo_tim'),
                          (QUAD, 'enc_tim'), (PWM_DIR, 'probe')]
    trace = []
    with preserve_layout(device, info, snapshot, message=MOTOR_RESTORED):
        a, b, servo, enc, probe = [device('add', t, label, 0)['instance'] for t, label in snapshot.temporary]
        device('set', f'{PWM_DIR}:{a}:1={pin["pwm"]}', f'{PWM_DIR}:{a}:2={pin["dir"]}',
               f'{PWM_DIR}:{a}:{PWM_DIR_UNIT}={shared}',
               f'{PWM_DIR}:{b}:1={pin["pwm_b"]}', f'{PWM_DIR}:{b}:2={pin["dir_b"]}',
               f'{PWM_DIR}:{b}:{PWM_DIR_UNIT}={shared}',
               f'{SERVO}:{servo}:1={pin["servo"]}', f'{SERVO}:{servo}:{SERVO_UNIT}={servo_timer}',
               f'{SERVO}:{servo}:{SERVO_DISARM_MODE}={HOLD_PARK}',
               f'{QUAD}:{enc}:1={pin["enc_a"]}', f'{QUAD}:{enc}:2={pin["enc_b"]}',
               f'{QUAD}:{enc}:{QUAD_UNIT}={encoder}')
        refusals = {}
        for name, probe_pin, unit, detail in (
                ('frequency', pin['pwm_freq'], shared, DETAIL_FREQUENCY_CONFLICT),
                ('encoder_timer', pin['pwm_busy'], encoder, DETAIL_UNIT_BUSY),
                ('reserved_tim5', pin['pwm_reserved'], 5, DETAIL_INVALID_UNIT)):
            refused = device('set', f'{PWM_DIR}:{probe}:1={probe_pin}', f'{PWM_DIR}:{probe}:{PWM_DIR_UNIT}={unit}',
                             f'{PWM_DIR}:{probe}:5=20000', code=5)
            refusals[name] = (refused.get('result'), refused.get('detail'))
            assert refusals[name] == (RESULT_INVALID_ARGUMENT, detail), (name, refused)
        device('remove', PWM_DIR, probe)
        set_rates(device, info, LOOP_RATE)
        device.reboot()
        states = {(x['type'], x['instance']): x['state'] for x in device('instances')}
        started = [(PWM_DIR, a), (PWM_DIR, b), (SERVO, servo), (QUAD, enc)]
        assert all(states[key] == 0 for key in started), ('pin types failed to start; check diag-entries', states)

        # Samples: a applied, a forced, b applied, b forced, servo pulse, servo active, count.
        io = Groups(device, [f'{SERVO}:{servo}:512'],
                    [f'{PWM_DIR}:{a}:256', f'{PWM_DIR}:{a}:257', f'{PWM_DIR}:{b}:256', f'{PWM_DIR}:{b}:257',
                     f'{SERVO}:{servo}:258', f'{SERVO}:{servo}:259', f'{QUAD}:{enc}:258'], LOOP_RATE, trace)

        def wait(predicate, what, command=None, timeout=3.0):
            deadline = time.monotonic() + timeout
            while True:
                if command is not None:
                    io.command(command)
                s = io.sample()
                if predicate(s):
                    return s
                assert time.monotonic() < deadline, (what, s)
                time.sleep(.02)

        s = wait(lambda s: s[5] is True, 'disarmed: hold_park pulses')
        assert s[1] is True and s[3] is True and s[0] == 0 and s[2] == 0, ('both outputs forced', s)
        assert abs(s[4] - PARK_US) < 1.0 and s[6] == 0, ('park pulse, still count', s)
        device('arm')
        target = 0.5
        s = wait(lambda s: s[1] is False and s[3] is False and abs(s[4] - servo_pulse_us(target)) < 1.0,
                 'armed: both channels released, servo commanded', command=[target])
        assert s[0] == 0 and s[2] == 0 and s[5] is True and s[6] == 0, s
        device('disarm')
        s = wait(lambda s: s[1] is True and s[3] is True, 'disarmed: both channels forced again')
        assert abs(s[4] - PARK_US) < 1.0 and s[5] is True, ('servo back to park', s)
        evidence.metric('refusals', refusals)
        evidence.metric('samples', len(trace))
