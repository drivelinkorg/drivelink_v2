"""Qualified RP2350 Harness v1 fixture HIL tests."""
from __future__ import annotations

from pathlib import Path
import sys
import time
from typing import TYPE_CHECKING

import pytest

from bench import preflight, preserve_layout
from bench.fixture import (
    FixtureError,
    GpioMode,
    ResetAction,
    check_disarm_to_safe,
    check_reversal_rule,
    measure_watchdog_active_window,
    open_fixture_for_reset,
    verify_host_clock,
)

UART_COMM_DIR = Path(__file__).resolve().parents[3] / 'firmware' / 'test' / 'uart_comm'
if str(UART_COMM_DIR) not in sys.path:
    sys.path.insert(0, str(UART_COMM_DIR))

from protocol import CORE_PROTOCOL_VERSION, UartCommProto, command_group_payload, decode_time_reply, time_ping_payload  # noqa: E402

if TYPE_CHECKING:
    from smoke_core_firmware import Client

PID, MOCK_FB, PWM_DIR, QUAD, SERVO = 0x20, 113, 0x21, 0x22, 0x23


def _capture_servo(fix, chan_mask: int, duration_s: float):
    fix.capture_start(chan_mask, stream_bulk=False)
    time.sleep(duration_s)
    return fix.capture_stop()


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


def _ordered_s3_time_and_pico_clock(client: Client, fix, ident: int):
    from smoke_protocol_firmware import TIME_REQUEST, TIME_RESPONSE

    client.proto.send_command(TIME_REQUEST, time_ping_payload(ident))
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        kind, payload = client.proto.read_frame(timeout=max(0.01, deadline - time.monotonic()))
        if kind == TIME_RESPONSE:
            echoed, rx_us, tx_us = decode_time_reply(payload)
            assert echoed == ident and 0 < rx_us <= tx_us
            return (rx_us, tx_us), fix.get_clock()
    raise TimeoutError('S3 TIME_PING reply timed out')


def _open_uart_client(port: str, timeout_s: float = 3.0) -> Client:
    import serial
    from smoke_core_firmware import Client

    deadline = time.monotonic() + timeout_s
    while True:
        ser = serial.Serial(baudrate=921600, timeout=0.1)
        ser.port = port
        ser.dtr = False
        ser.rts = False
        try:
            ser.open()
            client = Client.__new__(Client)
            client.serial = ser
            client.proto = UartCommProto(ser)
            client.seq = 0
            return client
        except (serial.SerialException, PermissionError, OSError):
            try:
                ser.close()
            except Exception:
                pass
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)


def _s3_status(client: Client, *, flush: bool = False) -> dict[str, int]:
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
    raise TimeoutError('S3 status frame did not arrive')


def _us_to_capture_tick(uptime_us: int, start_uptime_us: int, tick_hz: int, margin_us: int = 50) -> int:
    delta_us = uptime_us - start_uptime_us + margin_us
    return max(0, (delta_us * tick_hz) // 1_000_000)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-PICO',),
)
def test_fixture_self_qualification(fixture, evidence):
    qual = fixture.client.self_qual()
    evidence.metric('self_qual', qual.to_dict())
    assert qual.overall_pass, qual.to_dict()
    assert qual.handoff_ok, qual.to_dict()
    assert qual.clk_pass, qual.to_dict()
    assert qual.quad_tx_underruns == 0, qual.to_dict()
    assert all(p.passed for p in qual.pwm), qual.to_dict()
    assert all(q.passed for q in qual.quad), qual.to_dict()


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-PWM',),
)
def test_fixture_pwm(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'fix_pwm_fb'), (PWM_DIR, 'fix_pwm'), (PID, 'fix_pwm_pid')]
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    with preserve_layout(device, info, snapshot, abort_capture=True):
        fb = device('add', MOCK_FB, 'fix_pwm_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'fix_pwm', 0)['instance']
        pid = device('add', PID, 'fix_pwm_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={inv.fixture_pin_for("pwm")}',
               f'{PWM_DIR}:{pwm}:2={inv.fixture_pin_for("dir")}',
               f'{PWM_DIR}:{pwm}:5=5000',
               f'{PWM_DIR}:{pwm}:6=0')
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
                tol_duty = max(0.01, freq / 10_000_000.0)
                for seq, duty in enumerate((0.25, 0.50, 0.75)):
                    device('cmd-send', 0, seq, str(duty))
                    stop = _capture_servo(fixture.client, 0x03, 0.12)
                    ch_pwm, ch_dir = stop.channels[0], stop.channels[1]
                    assert ch_pwm.overflow_count == 0 and ch_dir.overflow_count == 0, stop
                    meas_hz = ch_pwm.avg_freq_hz(tick_hz)
                    meas_duty = ch_pwm.avg_duty()
                    assert meas_hz is not None and abs(meas_hz - freq) / freq <= 0.01, (freq, meas_hz)
                    assert meas_duty is not None and abs(meas_duty - duty) <= tol_duty, (freq, duty, meas_duty)
                    assert ch_dir.edges == 0 and ch_dir.final_level == 0, ch_dir
                    measurements.append({'freq_hz': freq, 'duty': duty, 'meas_hz': meas_hz, 'meas_duty': meas_duty})

                device('cmd-send', 0, 10, '-0.50')
                stop_rev = _capture_servo(fixture.client, 0x03, 0.12)
                ch_pwm, ch_dir = stop_rev.channels[0], stop_rev.channels[1]
                assert ch_pwm.overflow_count == 0 and ch_dir.overflow_count == 0, stop_rev
                assert ch_dir.edges == 0 and ch_dir.initial_level == 1 and ch_dir.final_level == 1, ch_dir
                meas_duty = ch_pwm.avg_duty()
                assert meas_duty is not None and abs(meas_duty - 0.50) <= tol_duty, (freq, meas_duty)
                measurements.append({'freq_hz': freq, 'duty': -0.50, 'dir_level': ch_dir.final_level, 'meas_duty': meas_duty})
            finally:
                device('disarm')
                device('cmd-clear', 0)

    evidence.metric('pwm_sweep', measurements)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('S5-2',),
)
def test_fixture_servo(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(SERVO, 'fix_servo')]
    tick_hz = fixture.hello.capture_tick_hz
    measurements = []

    with preserve_layout(device, info, snapshot, abort_capture=True):
        srv = device('add', SERVO, 'fix_servo', 0)['instance']
        device('set',
               f'{SERVO}:{srv}:1={inv.fixture_pin_for("servo")}',
               f'{SERVO}:{srv}:2=50',
               f'{SERVO}:{srv}:14=0',
               f'{SERVO}:{srv}:15=0')
        device('set', '0:0:4=2000')
        device.reboot()
        device('set',
               f'{SERVO}:{srv}:3=1000',
               f'{SERVO}:{srv}:4=2000',
               f'{SERVO}:{srv}:5=-1.0',
               f'{SERVO}:{srv}:6=1.0',
               f'{SERVO}:{srv}:7=-1.0',
               f'{SERVO}:{srv}:8=1.0',
               f'{SERVO}:{srv}:10=0',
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
                    stop = _capture_servo(fixture.client, 0x04, dur)
                    ch = stop.channels[0]
                    assert ch.overflow_count == 0, ch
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

        # S5-2 disarm behaviors at 50 Hz
        device('set', f'{SERVO}:{srv}:2=50')
        device.reboot()
        device('set', f'{SERVO}:{srv}:10=0')
        device('cmd-config', 0, 0, f'{SERVO}:{srv}:512')
        device('arm')
        device('cmd-send', 0, 0, '0.0')
        time.sleep(0.05)
        device('disarm')
        time.sleep(0.03)
        stop_off = _capture_servo(fixture.client, 0x04, 0.25)
        ch_off = stop_off.channels[0]
        assert ch_off.overflow_count == 0 and ch_off.edges == 0 and ch_off.initial_level == 0 and ch_off.final_level == 0, ch_off

        device('set', f'{SERVO}:{srv}:10=1', f'{SERVO}:{srv}:11=0.0')
        device('arm')
        device('cmd-send', 0, 0, '-1.0')
        time.sleep(0.05)
        device('disarm')
        time.sleep(0.03)
        stop_park = _capture_servo(fixture.client, 0x04, 0.25)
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
    checklist=('C2B-REVERSAL',),
)
def test_fixture_reversal(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None and bench.protocol_port is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'fix_rev_fb'), (PWM_DIR, 'fix_rev_pwm'), (PID, 'fix_rev_pid')]
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True):
        fb = device('add', MOCK_FB, 'fix_rev_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'fix_rev_pwm', 0)['instance']
        pid = device('add', PID, 'fix_rev_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={inv.fixture_pin_for("pwm")}',
               f'{PWM_DIR}:{pwm}:2={inv.fixture_pin_for("dir")}',
               f'{PWM_DIR}:{pwm}:5=5000',
               f'{PWM_DIR}:{pwm}:6=0')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '5:0:1=1000', '0:0:4=1000')
        device.reboot()

        c = _open_uart_client(bench.protocol_port)
        try:
            c.connect()
            import struct
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            c.request(1, 2)
            _s3_status(c)
            cs = fixture.client.capture_start(0x03, stream_bulk=True)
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

        pwm_edges = fixture.client.drain_edges(0)
        dir_edges = fixture.client.drain_edges(1)
        rev = check_reversal_rule(
            pwm_edges,
            dir_edges,
            capture_tick_hz=tick_hz,
            min_zero_period_s=1.0 / 5000.0,
            initial_pwm_level=cs.initial_levels & 1,
            capture_start_tick=0,
        )
        assert rev['dir_transitions'] >= 3, rev
        evidence.metric('reversal', rev)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-DISARM',),
)
def test_fixture_disarm(device, fixture, bench, evidence):
    import struct

    inv = bench.inventory
    assert inv is not None and bench.protocol_port is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'fix_dis_fb'), (PWM_DIR, 'fix_dis_pwm'), (PID, 'fix_dis_pid')]
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True):
        fb = device('add', MOCK_FB, 'fix_dis_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'fix_dis_pwm', 0)['instance']
        pid = device('add', PID, 'fix_dis_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={inv.fixture_pin_for("pwm")}',
               f'{PWM_DIR}:{pwm}:2={inv.fixture_pin_for("dir")}',
               f'{PWM_DIR}:{pwm}:5=5000',
               f'{PWM_DIR}:{pwm}:6=0')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '0:0:4=1000')
        device.reboot()

        c = _open_uart_client(bench.protocol_port)
        try:
            c.connect()
            _, clk_sync = _ordered_s3_time_and_pico_clock(c, fixture.client, 0x4100)
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            c.request(1, 2)
            _s3_status(c)
            cs = fixture.client.capture_start(0x01, stream_bulk=True)
            assert clk_sync.uptime_us <= cs.start_uptime_us
            val = struct.unpack('<I', struct.pack('<f', 0.5))[0]
            c.proto.send_command(ch_id, command_group_payload(epoch, 0, (val,)))
            _poll_bulk_for(fixture.client, 0.08)

            clk_before = fixture.client.get_clock()
            c.request(1, 3, msg_type=0x03)
            clk_after = fixture.client.get_clock()
            _poll_bulk_for(fixture.client, 0.30)
            stop = fixture.client.capture_stop()
            st_post = _s3_status(c, flush=True)
            assert st_post['arm_state'] == 0
            c.request(5, 5, b'\x00')
        finally:
            c.serial.close()
            time.sleep(0.05)

        edges = fixture.client.drain_edges(0)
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
            initial_level=cs.initial_levels & 1,
            max_latency_s=0.010,
        )
        evidence.metric('disarm_latency_s', latency_s)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-WATCHDOG',),
)
def test_fixture_watchdog(device, fixture, bench, evidence):
    import struct

    inv = bench.inventory
    assert inv is not None and bench.protocol_port is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(MOCK_FB, 'fix_wdt_fb'), (PWM_DIR, 'fix_wdt_pwm'), (PID, 'fix_wdt_pid')]
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True):
        fb = device('add', MOCK_FB, 'fix_wdt_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'fix_wdt_pwm', 0)['instance']
        pid = device('add', PID, 'fix_wdt_pid', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={inv.fixture_pin_for("pwm")}',
               f'{PWM_DIR}:{pwm}:2={inv.fixture_pin_for("dir")}',
               f'{PWM_DIR}:{pwm}:5=5000',
               f'{PWM_DIR}:{pwm}:6=0')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set', '0:0:4=100')
        device.reboot()

        c = _open_uart_client(bench.protocol_port)
        try:
            c.connect()
            _, clk_sync = _ordered_s3_time_and_pico_clock(c, fixture.client, 0x4200)
            grp = c.request(5, 4, bytes((0, 0, 1)) + struct.pack('<BBH', PID, pid, 514))
            epoch, ch_id = grp[0], grp[1]
            cs = fixture.client.capture_start(0x01, stream_bulk=True)
            assert clk_sync.uptime_us <= cs.start_uptime_us
            assert (cs.initial_levels & 1) == 0
            c.request(1, 2)
            _poll_bulk_for(fixture.client, 0.02)

            clk_before = fixture.client.get_clock()
            val = struct.unpack('<I', struct.pack('<f', 0.5))[0]
            c.proto.send_command(ch_id, command_group_payload(epoch, 0, (val,)))
            clk_after = fixture.client.get_clock()

            _poll_bulk_for(fixture.client, 0.40)
            stop = fixture.client.capture_stop()
            st_post = _s3_status(c, flush=True)
            assert st_post['arm_state'] == 0 and st_post['last_disarm_reason'] == 2, st_post
            c.request(5, 5, b'\x00')
        finally:
            c.serial.close()
            time.sleep(0.05)

        edges = fixture.client.drain_edges(0)
        stim_earliest = _us_to_capture_tick(clk_before.uptime_us, cs.start_uptime_us, tick_hz, margin_us=-50)
        stim_latest = _us_to_capture_tick(clk_after.uptime_us, cs.start_uptime_us, tick_hz, margin_us=50)
        shutdown_tick = stim_latest + int(0.115 * tick_hz)
        obs_end = _us_to_capture_tick(stop.stop_uptime_us, cs.start_uptime_us, tick_hz, margin_us=0)
        bracket_s = (stim_latest - stim_earliest) / tick_hz
        active_s, stray = measure_watchdog_active_window(
            edges,
            capture_tick_hz=tick_hz,
            capture_start_tick=0,
            stimulus_tick=stim_earliest,
            shutdown_tick=shutdown_tick,
            observation_end_tick=obs_end,
        )
        assert stray == 0, stray
        if abs(active_s - 0.098) < bracket_s or abs(active_s - 0.115) < bracket_s:
            pytest.fail(f'watchdog bracket uncertainty {bracket_s*1e3:.3f} ms straddles limit at {active_s*1e3:.3f} ms')
        assert 0.098 <= active_s <= 0.115, active_s
        evidence.metric('watchdog_active_s', active_s)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-ENCODER',),
)
def test_fixture_encoder(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [(QUAD, 'fix_enc')]
    metrics = {}

    def read_count() -> int:
        return int(device('sub-stream', 0)['typed_values'][0])

    def hold_low() -> None:
        for p in (9, 10):
            fixture.client.gpio_config(p, GpioMode.OUTPUT, initial_level=0)
        assert fixture.client.gpio_read((1 << 9) | (1 << 10)).levels_mask == 0

    def prepare_quad_start() -> None:
        hold_low()
        for p in (9, 10):
            fixture.client.gpio_config(p, GpioMode.INPUT_PULL_DOWN)
        assert fixture.client.gpio_read((1 << 9) | (1 << 10)).levels_mask == 0

    with preserve_layout(device, info, snapshot, abort_capture=True):
        enc = device('add', QUAD, 'fix_enc', 0)['instance']
        device('set',
               f'{QUAD}:{enc}:1={inv.fixture_pin_for("enc_a")}',
               f'{QUAD}:{enc}:2={inv.fixture_pin_for("enc_b")}',
               f'{QUAD}:{enc}:3=false',
               f'{QUAD}:{enc}:8=100',
               f'{QUAD}:{enc}:9=0')
        hold_low()
        device.reboot()
        device('sub-config', 0, 0, 1, f'{QUAD}:{enc}:258')
        try:
            def run_edges(edge_hz: int, direction: int, count: int, **quad_kw) -> int:
                prepare_quad_start()
                time.sleep(0.05)
                c0 = read_count()
                fixture.client.quad_start(edge_hz, dir=direction, edge_count=count, **quad_kw)
                st = _wait_quad_done(fixture.client, timeout_s=5.0)
                assert st.tx_underrun_count == 0, st
                time.sleep(0.05)
                c1 = read_count()
                stop = fixture.client.quad_stop()
                assert stop.edges_emitted == count and stop.tx_underrun_count == 0, stop
                hold_low()
                return c1 - c0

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

            # Glitch filter = 1000 ns rejects 400 ns bounce glitches
            device('set', f'{QUAD}:{enc}:8=1000')
            device.reboot()
            device('sub-config', 0, 0, 1, f'{QUAD}:{enc}:258')
            d_gl = run_edges(10_000, 1, 2_000, glitch_width_ns=400, glitch_every_n=10, glitch_chan_mask=1)
            assert d_gl == 2_000, d_gl

            prepare_quad_start()
            time.sleep(0.02)
            c0 = read_count()
            gl = fixture.client.quad_glitch(1, 400, 5000, 200)
            assert gl.emitted == 200 and gl.tx_underrun_count == 0
            hold_low()
            time.sleep(0.02)
            c1 = read_count()
            assert c1 - c0 == 0, c1 - c0

            # Glitch filter = 10000 ns rejects 500 kHz (4 us half-period) while passing 20 kHz (100 us half-period)
            device('set', f'{QUAD}:{enc}:8=10000')
            device.reboot()
            device('sub-config', 0, 0, 1, f'{QUAD}:{enc}:258')
            d_rej = run_edges(500_000, 1, 4_000)
            assert d_rej == 0, d_rej
            d_pass = run_edges(20_000, 1, 4_000)
            assert d_pass == 4_000, d_pass

            metrics = {
                'pos_70k': d_pos,
                'neg_70k': d_neg,
                'pos_500k_100k': d_500k,
                'invert_4k': d_inv,
                'glitch_1000ns_stream': d_gl,
                'glitch_1000ns_burst_delta': c1 - c0,
                'glitch_10000ns_500k': d_rej,
                'glitch_10000ns_20k': d_pass,
            }
        finally:
            for p in (9, 10):
                fixture.client.gpio_config(p, GpioMode.INPUT_HIZ)
            device('sub-clear', 0)

    evidence.metric('encoder', metrics)


@pytest.mark.hil(
    needs=('bare', 'fixture'),
    image='normal',
    targets=('bench',),
    checklist=('C2B-CROSS-CLOCK',),
)
def test_fixture_cross_clock(device, fixture, bench, evidence):
    inv = bench.inventory
    assert inv is not None
    info, snapshot = preflight(device)
    snapshot.temporary = [
        (MOCK_FB, 'fix_clk_fb'),
        (PWM_DIR, 'fix_clk_pwm'),
        (PID, 'fix_clk_pid'),
        (SERVO, 'fix_clk_srv'),
    ]
    tick_hz = fixture.hello.capture_tick_hz

    with preserve_layout(device, info, snapshot, abort_capture=True):
        fb = device('add', MOCK_FB, 'fix_clk_fb', 0)['instance']
        pwm = device('add', PWM_DIR, 'fix_clk_pwm', 0)['instance']
        pid = device('add', PID, 'fix_clk_pid', 0)['instance']
        srv = device('add', SERVO, 'fix_clk_srv', 0)['instance']
        device('set',
               f'{PWM_DIR}:{pwm}:1={inv.fixture_pin_for("pwm")}',
               f'{PWM_DIR}:{pwm}:2={inv.fixture_pin_for("dir")}',
               f'{PWM_DIR}:{pwm}:5=25000',
               f'{PWM_DIR}:{pwm}:6=0')
        device('set',
               f'{PID}:{pid}:1={(PWM_DIR << 8) | pwm}',
               f'{PID}:{pid}:2={(MOCK_FB << 8) | fb}')
        device('set',
               f'{SERVO}:{srv}:1={inv.fixture_pin_for("servo")}',
               f'{SERVO}:{srv}:2=50',
               f'{SERVO}:{srv}:14=0',
               f'{SERVO}:{srv}:15=0')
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
            stop = _capture_servo(fixture.client, 0x05, 0.35)
        finally:
            device('disarm')
            device('cmd-clear', 0)

        ch_pwm, ch_srv = stop.channels[0], stop.channels[1]
        assert ch_pwm.overflow_count == 0 and ch_srv.overflow_count == 0, stop
        pwm_hz = ch_pwm.avg_freq_hz(tick_hz)
        srv_hz = ch_srv.avg_freq_hz(tick_hz)
        highs = (ch_srv.edges - ch_srv.initial_level - ch_srv.final_level) // 2
        srv_us = (ch_srv.high_sum_ticks / highs) * 1e6 / tick_hz
        assert pwm_hz is not None and abs(pwm_hz - 25000.0) / 25000.0 <= 0.002, pwm_hz
        assert srv_hz is not None and abs(srv_hz - 50.0) / 50.0 <= 0.002, srv_hz
        assert abs(srv_us - 1500.0) <= 1.0, srv_us

    remaining = 60.5 - (time.monotonic() - fixture.session_clock_start.host_mid_s)
    if remaining > 0.0:
        time.sleep(remaining)
    clk_cmp = verify_host_clock(
        fixture.session_clock_start,
        fixture.client.get_clock(),
        min_window_s=60.0,
        max_rel_err=0.005,
    )
    evidence.metric('cross_clock', {'pwm_hz': pwm_hz, 'servo_hz': srv_hz, 'servo_us': srv_us, 'host_clock': clk_cmp})


@pytest.mark.hil(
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
