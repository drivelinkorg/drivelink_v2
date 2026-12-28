"""Qualified RP2350 Harness v1 fixture HIL tests."""
from __future__ import annotations

import time
from typing import TYPE_CHECKING

import pytest

from bench import preflight, preserve_layout
from bench.fixture import GpioMode, ResetAction, open_fixture_for_reset, verify_host_clock
from hil import _fixture_checks as checks

if TYPE_CHECKING:
    from smoke_core_firmware import Client

QUAD_PINS = (9, 10)


def _open_uart_client(port: str, timeout_s: float = 3.0) -> Client:
    import serial

    deadline = time.monotonic() + timeout_s
    while True:
        ser = serial.Serial(baudrate=921600, timeout=0.1)
        ser.port = port
        ser.dtr = False
        ser.rts = False
        try:
            ser.open()
            break
        except (serial.SerialException, PermissionError, OSError):
            try:
                ser.close()
            except Exception:
                pass
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)
    client = checks.protocol_client(ser)
    try:
        client.connect()
    except BaseException:
        ser.close()
        raise
    return client


def _board(bench) -> checks.Board:
    inv, port = bench.inventory, bench.protocol_port
    assert inv is not None and port is not None
    return checks.Board(
        open_client=lambda: _open_uart_client(port),
        pwm_chan=0,
        dir_chan=1,
        servo_chan=2,
        pwm_pins=(inv.fixture_pin_for('pwm'), inv.fixture_pin_for('dir')),
        servo_pin=inv.fixture_pin_for('servo'),
        servo_units=('14=0', '15=0'),
    )


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-PICO',),
)
def test_fixture_self_qualification(fixture, evidence):
    qual = fixture.client.self_qual()
    evidence.metric('self_qual', qual.to_dict())
    checks.check_self_qualification(qual)


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-PWM',),
)
def test_fixture_pwm(device, fixture, bench, evidence):
    evidence.metric('pwm_sweep', checks.measure_pwm_sweep(
        device, fixture, _board(bench), ('fix_pwm_fb', 'fix_pwm', 'fix_pwm_pid'),
        tol_duty=lambda freq: max(0.01, freq / 10_000_000.0)))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('S5-2',),
)
def test_fixture_servo(device, fixture, bench, evidence):
    evidence.metric('servo_sweep', checks.measure_servo_sweep(device, fixture, _board(bench), 'fix_servo'))


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-REVERSAL',),
)
def test_fixture_reversal(device, fixture, bench, evidence):
    checks.measure_reversal(device, fixture, _board(bench), ('fix_rev_fb', 'fix_rev_pwm', 'fix_rev_pid'),
                            evidence)


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-DISARM',),
)
def test_fixture_disarm(device, fixture, bench, evidence):
    checks.measure_disarm_latency(device, fixture, _board(bench), ('fix_dis_fb', 'fix_dis_pwm', 'fix_dis_pid'),
                                  evidence)


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-WATCHDOG',),
)
def test_fixture_watchdog(device, fixture, bench, evidence):
    run = checks.measure_watchdog(device, fixture, _board(bench), ('fix_wdt_fb', 'fix_wdt_pwm', 'fix_wdt_pid'),
                                  evidence, clock_after=lambda _client: fixture.client.get_clock())
    active_s = run.active_s
    bracket_s = (run.stimulus.latest - run.stimulus.earliest) / fixture.hello.capture_tick_hz
    if abs(active_s - 0.098) < bracket_s or abs(active_s - 0.115) < bracket_s:
        pytest.fail(f'watchdog bracket uncertainty {bracket_s*1e3:.3f} ms straddles limit at {active_s*1e3:.3f} ms')
    assert 0.098 <= active_s <= 0.115, active_s


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-ENCODER',),
)
def test_fixture_encoder(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(checks.QUAD, 'fix_enc')]
    rig = checks.EncoderRig(device, fixture.client, QUAD_PINS)

    with preserve_layout(device, info, snapshot, abort_capture=True):
        rig.add('fix_enc', inv.fixture_pin_for('enc_a'), inv.fixture_pin_for('enc_b'), unit=0)
        try:
            metrics = rig.check_counting()

            # Glitch filter = 1000 ns rejects 400 ns bounce glitches
            rig.set_filter(1000)
            d_gl = rig.run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1)
            assert d_gl == 2_000, d_gl
            burst, burst_delta = rig.burst()
            assert burst.emitted == 200 and burst.tx_underrun_count == 0, burst
            assert burst_delta == 0, burst_delta

            # Glitch filter = 10000 ns rejects 500 kHz (4 us half-period) while passing 20 kHz (100 us half-period)
            rig.set_filter(10000)
            d_rej = rig.run_edges(500_000, 1, 4_000)
            assert d_rej == 0, d_rej
            d_pass = rig.run_edges(20_000, 1, 4_000)
            assert d_pass == 4_000, d_pass
        finally:
            for pin in QUAD_PINS:
                fixture.client.gpio_config(pin, GpioMode.INPUT_HIZ)
            device('sub-clear', 0)

    evidence.metric('encoder', {
        **metrics,
        'glitch_1000ns_stream': d_gl,
        'glitch_1000ns_burst_delta': burst_delta,
        'glitch_10000ns_500k': d_rej,
        'glitch_10000ns_20k': d_pass,
    })


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-CROSS-CLOCK',),
)
def test_fixture_cross_clock(device, fixture, bench, evidence):
    labels = ('fix_clk_fb', 'fix_clk_pwm', 'fix_clk_pid', 'fix_clk_srv')
    with checks.cross_clock_signals(device, fixture, _board(bench), labels) as metrics:
        pass

    remaining = 60.5 - (time.monotonic() - fixture.session_clock_start.host_mid_s)
    if remaining > 0.0:
        time.sleep(remaining)
    clk_cmp = verify_host_clock(
        fixture.session_clock_start,
        fixture.client.get_clock(),
        min_window_s=60.0,
        max_rel_err=0.005,
    )
    evidence.metric('cross_clock', {**metrics, 'host_clock': clk_cmp})


@pytest.mark.hil(
    group='measured',
    needs=('bare', 'fixture'),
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
