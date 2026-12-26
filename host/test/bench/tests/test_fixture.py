"""Offline tests for Fixture Protocol v4, signal cleanup, and trace reductions."""
import struct
import unittest
from unittest import mock

from bench.fixture import (
    BulkEdgeFlag,
    Capability,
    CaptureFlag,
    CapturedEdge,
    ChannelKind,
    ChannelRole,
    ClockReading,
    FixtureClient,
    FixtureError,
    GpioMode,
    MsgType,
    PROTO_VERSION,
    REBOOT_TO_BOOTSEL_MAGIC,
    ResetAction,
    Status,
    check_disarm_to_safe,
    check_reversal_rule,
    cobs_decode,
    cobs_encode,
    crc16_ccitt,
    decode_frame,
    decode_bulk_edge_stream_payload,
    decode_capture_read_payload,
    encode_frame,
    measure_watchdog_active_window,
    summarize_edges,
    verify_bracketed_clock,
    verify_host_clock,
)


class FakeSerialStream:
    """In-memory serial stream double driven by a request handler."""

    def __init__(self, handler):
        self._handler = handler
        self.tx_log = bytearray()
        self._rx_buf = bytearray()
        self._tx_acc = bytearray()
        self.closed = False

    def write(self, data: bytes) -> int:
        self.tx_log.extend(data)
        self._tx_acc.extend(data)
        while True:
            idx = self._tx_acc.find(0x00)
            if idx < 0:
                break
            enc = bytes(self._tx_acc[:idx])
            del self._tx_acc[:idx + 1]
            if not enc:
                continue
            frame = decode_frame(enc)
            reply = self._handler(frame)
            if reply:
                self._rx_buf.extend(reply)
        return len(data)

    def flush(self) -> None:
        pass

    @property
    def in_waiting(self) -> int:
        return len(self._rx_buf)

    def read(self, size: int = 1) -> bytes:
        n = min(size, len(self._rx_buf))
        chunk = bytes(self._rx_buf[:n])
        del self._rx_buf[:n]
        return chunk

    def close(self) -> None:
        self.closed = True


def build_hello_payload(
    *,
    status: int = Status.OK,
    proto_ver: int = PROTO_VERSION,
    sys_clk_hz: int = 150000000,
    capture_tick_hz: int = 30000000,
    capabilities: int = (
        Capability.RESET_LINES | Capability.SELF_QUAL | Capability.REBOOT_BOOTSEL
        | Capability.CAPTURE | Capability.GPIO | Capability.QUADRATURE | Capability.CLOCK
        | Capability.H723_RESET | Capability.H723_SIGNALS
    ),
    board_id: bytes = bytes.fromhex('4bda4c051b115dbb'),
    fw_version: str = '0.3.2+gtest',
    channels: tuple[tuple[int, int, int, int], ...] = (
        (ChannelRole.LOOP_TX0, ChannelKind.SELF_QUAL_TX, 0, 0xFF),
        (ChannelRole.MAIN_EN, ChannelKind.RESET_OD, 18, 0xFF),
        (ChannelRole.H723_NRST, ChannelKind.RESET_OD, 22, 0xFF),
        (ChannelRole.H723_LED, ChannelKind.SENSE_IN, 26, 0xFF),
        (ChannelRole.H723_PWM_CAP, ChannelKind.CAPTURE_IN, 4, 0xFF),
    ),
) -> bytes:
    fw_bytes = fw_version.encode('utf-8')
    out = bytearray(
        struct.pack('<BHIII8sB', status, proto_ver, sys_clk_hz, capture_tick_hz, capabilities, board_id, len(fw_bytes))
    )
    out.extend(fw_bytes)
    out.append(len(channels))
    for role, kind, pin_a, pin_b in channels:
        out.extend(struct.pack('<4B', role, kind, pin_a, pin_b))
    return bytes(out)


def build_self_qual_payload(*, overall_pass: bool = True) -> bytes:
    status = Status.OK if overall_pass else Status.ERR_QUAL_FAILED
    out = bytearray(
        struct.pack(
            '<3B3IBIB',
            status,
            int(overall_pass),
            1,
            10000,
            300005,
            300000,
            1,
            0,
            4,
        )
    )
    pwm_rows = (
        (1000, 500000, 30000, 15000, 16, int(overall_pass)),
        (20000, 250000, 1500, 375, 48, 1),
        (100000, 750000, 300, 225, 96, 1),
        (50, 75000, 600000, 45000, 10, 1),
    )
    for row in pwm_rows:
        out.extend(struct.pack('<5IB', *row))
    out.append(2)
    quad_rows = (
        (1000, 24, 120000, 30000, 1, int(overall_pass)),
        (50000, 200, 2400, 600, -1, 1),
    )
    for row in quad_rows:
        out.extend(struct.pack('<4IbB', *row))
    return bytes(out)


def build_channel_summary(
    chan: int = 0,
    initial_level: int = 0,
    final_level: int = 0,
    overflow_count: int = 0,
    edges: int = 20,
    cycles: int = 10,
    min_period: int = 1500,
    max_period: int = 1500,
    period_sum: int = 15000,
    min_high: int = 750,
    max_high: int = 750,
    high_sum: int = 7500,
) -> bytes:
    return struct.pack(
        '<3B5IQ2IQ',
        chan,
        initial_level,
        final_level,
        overflow_count,
        edges,
        cycles,
        min_period,
        max_period,
        period_sum,
        min_high,
        max_high,
        high_sum,
    )


class FixtureCodecTest(unittest.TestCase):
    def test_crc16_matches_ccitt_false_check_value(self):
        self.assertEqual(crc16_ccitt(b'123456789'), 0x29B1)
        self.assertEqual(crc16_ccitt(b''), 0xFFFF)

    def test_cobs_round_trips_and_rejects_malformed(self):
        for raw in (b'', b'\x00', b'\x00\x00\x00', bytes((i % 250) + 1 for i in range(300))):
            enc = cobs_encode(raw)
            self.assertNotIn(0, enc)
            self.assertEqual(cobs_decode(enc), raw)

        for bad in (b'', b'\x00', b'\x05\x11', b'\x02\x00'):
            with self.assertRaises(ValueError):
                cobs_decode(bad)

    def test_golden_wire_vectors_match_cpp_native_tests(self):
        # Must stay byte-for-byte identical to fixture/test/native/test_codec.cpp.
        hello_wire = encode_frame(MsgType.HELLO_REQ, 0x1234)
        self.assertEqual(hello_wire, bytes([0x04, 0x01, 0x34, 0x12, 0x01, 0x02, 0x8E, 0x00]))
        decoded_hello = decode_frame(hello_wire[:-1])
        self.assertEqual(decoded_hello.msg_type, MsgType.HELLO_REQ)
        self.assertEqual(decoded_hello.seq, 0x1234)
        self.assertEqual(decoded_hello.payload, b'')

        reset_payload = struct.pack('<BBHH', 0, ResetAction.PULSE_RESET, 50, 100)
        reset_wire = encode_frame(MsgType.RESET_TARGET_REQ, 0x0005, reset_payload)
        self.assertEqual(
            reset_wire,
            bytes([0x03, 0x02, 0x05, 0x01, 0x01, 0x03, 0x01, 0x32, 0x02, 0x64, 0x03, 0x41, 0xE4, 0x00]),
        )

        cap_payload = struct.pack('<2B', 0x07, int(CaptureFlag.STREAM_BULK))
        cap_wire = encode_frame(MsgType.CAPTURE_START_REQ, 0x0009, cap_payload)
        self.assertEqual(
            cap_wire,
            bytes([0x03, 0x0D, 0x09, 0x01, 0x05, 0x07, 0x01, 0x99, 0x61, 0x00]),
        )


class FixtureClientTest(unittest.TestCase):
    def test_hello_reset_self_qual_bootsel_and_bulk_demux(self):
        seen_bulk = []
        seen_bootsel_magic = []

        def handler(frame):
            if frame.msg_type == MsgType.HELLO_REQ:
                # Prepend an unsolicited bulk stream frame before the control response.
                words = (0x80000010, 0x00000100)
                bulk_payload = struct.pack('<2BIHQ2I', 0, int(BulkEdgeFlag.FINAL_FLUSH), 0, 2, 0, *words)
                bulk = encode_frame(MsgType.BULK_EDGE_STREAM, 77, bulk_payload)
                rsp = encode_frame(MsgType.HELLO_RSP, frame.seq, build_hello_payload())
                return bulk + rsp
            if frame.msg_type == MsgType.RESET_TARGET_REQ:
                target_id, action, _, _ = struct.unpack('<BBHH', frame.payload)
                lines = 0x01 if action == ResetAction.HOLD_RESET else 0x00
                return encode_frame(MsgType.RESET_TARGET_RSP, frame.seq, struct.pack('<3B', Status.OK, target_id, lines))
            if frame.msg_type == MsgType.SELF_QUAL_REQ:
                return encode_frame(MsgType.SELF_QUAL_RSP, frame.seq, build_self_qual_payload(overall_pass=True))
            if frame.msg_type == MsgType.REBOOT_TO_BOOTSEL_REQ:
                (magic,) = struct.unpack('<I', frame.payload)
                seen_bootsel_magic.append(magic)
                return encode_frame(MsgType.REBOOT_TO_BOOTSEL_RSP, frame.seq, bytes([Status.OK]))
            raise AssertionError(f'unexpected msg_type {frame.msg_type}')

        stream = FakeSerialStream(handler)
        with FixtureClient(stream=stream, on_bulk=seen_bulk.append) as client:
            info = client.hello(expected_board_id='4BDA4C051B115DBB')
            self.assertEqual(info.proto_ver, 4)
            self.assertTrue(info.capabilities & Capability.H723_RESET)
            self.assertEqual(info.sys_clk_hz, 150000000)
            self.assertEqual(info.capture_tick_hz, 30000000)
            self.assertEqual(info.board_id, '4bda4c051b115dbb')
            self.assertEqual(info.fw_version, '0.3.2+gtest')
            self.assertEqual(len(info.channels), 5)
            self.assertTrue(info.capabilities & Capability.H723_SIGNALS)
            self.assertEqual(len(seen_bulk), 1)
            edges = client.drain_edges(0)
            self.assertEqual(edges, [CapturedEdge(0, 1, 0x10), CapturedEdge(0, 0, 0x100)])

            rst = client.reset_target(0, ResetAction.HOLD_RESET)
            self.assertTrue(rst.en_low)
            self.assertFalse(rst.boot_low)

            qual = client.self_qual()
            self.assertTrue(qual.overall_pass)
            self.assertTrue(qual.handoff_ok)
            self.assertTrue(qual.clk_pass)
            self.assertEqual(qual.clk_expected_ticks, 300000)
            self.assertEqual(len(qual.pwm), 4)
            self.assertEqual(len(qual.quad), 2)
            self.assertEqual(qual.to_dict()['pwm'][3]['target_hz'], 50)

            client.reboot_to_bootsel()
            self.assertEqual(seen_bootsel_magic, [REBOOT_TO_BOOTSEL_MAGIC])

    def test_v4_clock_gpio_quad_capture_and_auto_stop_on_close(self):
        calls = []
        seen_quad_targets = []

        def handler(frame):
            calls.append(MsgType(frame.msg_type))
            if frame.msg_type == MsgType.GET_CLOCK_REQ:
                return encode_frame(MsgType.GET_CLOCK_RSP, frame.seq, struct.pack('<BQI', Status.OK, 1234567, 150000000))
            if frame.msg_type == MsgType.GPIO_CONFIG_REQ:
                pin, mode, lvl = struct.unpack('<3B', frame.payload)
                if pin in (4, 5, 6, 7, 8, 11, 18, 27) and mode == GpioMode.OUTPUT:
                    return encode_frame(MsgType.GPIO_CONFIG_RSP, frame.seq, struct.pack('<4B', Status.ERR_BAD_ARG, pin, mode, 0))
                if pin == 18:
                    return encode_frame(MsgType.GPIO_CONFIG_RSP, frame.seq, struct.pack('<4B', Status.ERR_BAD_ARG, pin, mode, 0))
                return encode_frame(MsgType.GPIO_CONFIG_RSP, frame.seq, struct.pack('<4B', Status.OK, pin, mode, lvl))
            if frame.msg_type == MsgType.GPIO_READ_REQ:
                (mask,) = struct.unpack('<I', frame.payload)
                return encode_frame(MsgType.GPIO_READ_RSP, frame.seq, struct.pack('<BIQ', Status.OK, mask & 0x40, 2000))
            if frame.msg_type == MsgType.GPIO_WRITE_REQ:
                pin, lvl = struct.unpack('<2B', frame.payload)
                return encode_frame(MsgType.GPIO_WRITE_RSP, frame.seq, struct.pack('<3BQ', Status.OK, pin, lvl, 3000))
            if frame.msg_type == MsgType.QUAD_START_REQ:
                hz, *_, target_id = struct.unpack('<Ib3I2B', frame.payload)
                seen_quad_targets.append(('start', target_id))
                return encode_frame(MsgType.QUAD_START_RSP, frame.seq, struct.pack('<BIIQ', Status.OK, hz, 400, 4000))
            if frame.msg_type == MsgType.QUAD_STATUS_REQ:
                return encode_frame(MsgType.QUAD_STATUS_RSP, frame.seq, struct.pack('<2BQII', Status.OK, 1, 500, 2, 0))
            if frame.msg_type == MsgType.QUAD_STOP_REQ:
                return encode_frame(MsgType.QUAD_STOP_RSP, frame.seq, struct.pack('<BQII', Status.OK, 70000, 10, 0))
            if frame.msg_type == MsgType.QUAD_GLITCH_REQ:
                _, w, _, cnt, target_id = struct.unpack('<BIIHB', frame.payload)
                seen_quad_targets.append(('glitch', target_id))
                return encode_frame(MsgType.QUAD_GLITCH_RSP, frame.seq, struct.pack('<BIHI', Status.OK, w, cnt, 0))
            if frame.msg_type == MsgType.CAPTURE_START_REQ:
                mask, _ = struct.unpack('<2B', frame.payload)
                return encode_frame(MsgType.CAPTURE_START_RSP, frame.seq, struct.pack('<2BQB', Status.OK, mask, 5000, 0))
            if frame.msg_type == MsgType.CAPTURE_READ_REQ:
                # Emit 2 bulk chunks spanning a 31-bit wrap before returning CAPTURE_READ_RSP.
                b1 = encode_frame(
                    MsgType.BULK_EDGE_STREAM,
                    1,
                    struct.pack('<2BIHQ2I', 0, 0, 0, 2, 0, 0x80000000 | 0x7FFFFFF0, 0x00000000 | 0x7FFFFFFF),
                )
                b2 = encode_frame(
                    MsgType.BULK_EDGE_STREAM,
                    2,
                    struct.pack('<2BIHQ2I', 0, 0, 0, 2, 0x80000000, 0x80000010, 0x00000020),
                )
                summary = build_channel_summary(edges=4, cycles=2, period_sum=3000, high_sum=1500)
                rsp = encode_frame(MsgType.CAPTURE_READ_RSP, frame.seq, struct.pack('<BQB', Status.OK, 6000, 1) + summary)
                return b1 + b2 + rsp
            if frame.msg_type == MsgType.CAPTURE_STOP_REQ:
                summary = build_channel_summary(edges=0, cycles=0, period_sum=0, high_sum=0)
                rsp = encode_frame(MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<BQB', Status.OK, 7000, 1) + summary)
                final = encode_frame(MsgType.BULK_EDGE_STREAM, 3,
                                     struct.pack('<2BIHQ', 0, int(BulkEdgeFlag.FINAL_FLUSH), 0, 0, 0x80000000))
                return final + rsp
            raise AssertionError(f'unexpected msg_type {frame.msg_type}')

        stream = FakeSerialStream(handler)
        with FixtureClient(stream=stream) as client:
            clk = client.get_clock()
            self.assertEqual(clk.uptime_us, 1234567)
            self.assertEqual(clk.sys_clk_hz, 150000000)
            self.assertGreater(clk.host_mid_s, 0.0)
            self.assertGreaterEqual(clk.rtt_s, 0.0)
            self.assertLess(clk.rtt_s, 1.0)

            for ro_pin in (4, 6):
                with self.assertRaises(FixtureError) as ctx:
                    client.gpio_config(ro_pin, GpioMode.OUTPUT)
                self.assertEqual(ctx.exception.status, Status.ERR_BAD_ARG)

            cfg = client.gpio_config(28, GpioMode.OUTPUT, initial_level=1)
            self.assertEqual(cfg.level, 1)
            self.assertEqual(client.gpio_read(0x40).levels_mask, 0x40)
            self.assertEqual(client.gpio_write(28, 0).level, 0)

            gl = client.quad_glitch(0x01, 400, 5000, 12, target_id=2)
            self.assertEqual(gl.emitted, 12)
            qs = client.quad_start(100000, -1, edge_count=70000, glitch_width_ns=400, glitch_every_n=1000,
                                   glitch_chan_mask=1, target_id=2)
            self.assertEqual(qs.actual_edge_hz, 100000)
            self.assertTrue(client.quad_status().active)
            self.assertEqual(seen_quad_targets, [('glitch', 2), ('start', 2)])

            with self.assertRaises(FixtureError) as mixed_ctx:
                client.capture_start(0x11)
            self.assertEqual(mixed_ctx.exception.status, Status.ERR_BAD_ARG)

            cs = client.capture_start(0x01, stream_bulk=True)
            self.assertEqual(cs.active_mask, 0x01)
            cr = client.capture_read(0x01, reset_summary=True)
            self.assertAlmostEqual(cr.channels[0].avg_freq_hz(30000000), 20000.0)
            self.assertAlmostEqual(cr.channels[0].avg_duty(), 0.5)

            edges = client.drain_edges(0)
            self.assertEqual(client.bulk_dropped(0), 0)
            self.assertEqual(
                [e.tick64 for e in edges],
                [0x7FFFFFF0, 0x7FFFFFFF, (1 << 31) + 0x10, (1 << 31) + 0x20],
            )
            # Leave capture and quad active on exit; close() must stop both cleanly.

        self.assertIn(MsgType.CAPTURE_STOP_REQ, calls)
        self.assertIn(MsgType.QUAD_STOP_REQ, calls)

    def test_v4_h723_pio2_capture_bank_channels_4_to_7(self):
        def handler(frame):
            if frame.msg_type == MsgType.CAPTURE_START_REQ:
                mask, _ = struct.unpack('<2B', frame.payload)
                return encode_frame(MsgType.CAPTURE_START_RSP, frame.seq, struct.pack('<2BQB', Status.OK, mask, 5000, 0x10))
            if frame.msg_type == MsgType.CAPTURE_STOP_REQ:
                s4 = build_channel_summary(chan=4, initial_level=0, final_level=0, edges=2, cycles=1, period_sum=1500, high_sum=750)
                s7 = build_channel_summary(chan=7, initial_level=0, final_level=0, edges=0, cycles=0, period_sum=0, high_sum=0)
                f4 = encode_frame(MsgType.BULK_EDGE_STREAM, 1,
                                  struct.pack('<2BIHQ2I', 4, int(BulkEdgeFlag.FINAL_FLUSH), 0, 2, 0, 0x80000100, 0x000003EE))
                f7 = encode_frame(MsgType.BULK_EDGE_STREAM, 2,
                                  struct.pack('<2BIHQ', 7, int(BulkEdgeFlag.FINAL_FLUSH), 0, 0, 0))
                rsp = encode_frame(MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<BQB', Status.OK, 9000, 2) + s4 + s7)
                return f4 + f7 + rsp
            raise AssertionError(f'unexpected msg_type {frame.msg_type}')

        with FixtureClient(stream=FakeSerialStream(handler)) as client:
            cs = client.capture_start(0x90, stream_bulk=True)
            self.assertEqual(cs.active_mask, 0x90)
            self.assertEqual(cs.initial_levels, 0x10)
            stop = client.capture_stop()
            self.assertEqual([ch.chan for ch in stop.channels], [4, 7])
            self.assertEqual([e.tick64 for e in client.drain_edges(4)], [0x100, 0x3EE])
            self.assertEqual(client.drain_edges(7), [])

    def test_uncertain_quad_start_attempts_stop_on_close(self):
        requests = []

        def handler(frame):
            requests.append(frame.msg_type)
            if frame.msg_type == MsgType.QUAD_STOP_REQ:
                return encode_frame(MsgType.QUAD_STOP_RSP, frame.seq, struct.pack('<BQII', Status.OK, 1, 0, 0))
            return b''

        client = FixtureClient(stream=FakeSerialStream(handler), timeout_s=0.01).open()
        with self.assertRaises(TimeoutError):
            client.quad_start(1000)
        client.close()
        self.assertEqual(requests, [MsgType.QUAD_START_REQ, MsgType.QUAD_STOP_REQ])

    def test_lost_final_and_malformed_bulk_fail_stop_without_losing_reply(self):
        cases = (
            (b'', 'lacks a final'),
            (struct.pack('<2BIHQ', 0, 1, 2, 0, 0), 'dropped bulk'),
            (struct.pack('<2BIHQ', 4, 1, 0, 0, 0), 'invalid bulk'),
            (struct.pack('<2BIHQ', 0, 1, 0, 0, 0), 'received 0 bulk edges, expected 20'),
        )
        for payload, error in cases:
            with self.subTest(error=error):
                def handler(frame, payload=payload):
                    if frame.msg_type == MsgType.CAPTURE_START_REQ:
                        return encode_frame(MsgType.CAPTURE_START_RSP, frame.seq, struct.pack('<2BQB', 0, 1, 23, 0))
                    self.assertEqual(frame.msg_type, MsgType.CAPTURE_STOP_REQ)
                    final = encode_frame(MsgType.BULK_EDGE_STREAM, 7, payload) if payload else b''
                    return final + encode_frame(
                        MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<BQB', 0, 42, 1) + build_channel_summary()
                    )

                with FixtureClient(stream=FakeSerialStream(handler)) as client:
                    client.capture_start(1, stream_bulk=True)
                    with self.assertRaisesRegex(FixtureError, 'active'):
                        client.capture_start(1)
                    with self.assertRaisesRegex(FixtureError, error):
                        client.capture_stop()

    def test_matching_bulk_count_does_not_hide_a_wrong_final_level(self):
        def handler(frame):
            if frame.msg_type == MsgType.CAPTURE_START_REQ:
                return encode_frame(MsgType.CAPTURE_START_RSP, frame.seq, struct.pack('<2BQB', 0, 1, 23, 0))
            self.assertEqual(frame.msg_type, MsgType.CAPTURE_STOP_REQ)
            final = struct.pack('<2BIHQI', 0, 1, 0, 1, 0, 0x80000001)
            summary = build_channel_summary(edges=1, final_level=0)
            return (encode_frame(MsgType.BULK_EDGE_STREAM, 7, final)
                    + encode_frame(MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<BQB', 0, 42, 1) + summary))

        with FixtureClient(stream=FakeSerialStream(handler)) as client:
            client.capture_start(1, stream_bulk=True)
            with self.assertRaisesRegex(FixtureError, 'disagree on the final level'):
                client.capture_stop()

    def test_oversize_rx_resynchronizes_at_the_next_delimiter(self):
        def handler(frame):
            return b'x' * 5000 + b'\x00' + encode_frame(MsgType.HELLO_RSP, frame.seq, build_hello_payload())

        with FixtureClient(stream=FakeSerialStream(handler)) as client:
            self.assertEqual(client.hello().proto_ver, PROTO_VERSION)

    def test_summary_and_bulk_wire_boundaries(self):
        summary = build_channel_summary(period_sum=0x123456789, high_sum=0x1FEDCBA98)
        self.assertEqual(len(summary), 47)
        result = decode_capture_read_payload(struct.pack('<BQB', 0, 0xABCDEF0123, 1) + summary)
        self.assertEqual(result.channels[0].period_sum_ticks, 0x123456789)
        self.assertEqual(result.channels[0].high_sum_ticks, 0x1FEDCBA98)
        for header in ((0, 2, 0, 0, 0), (8, 0, 0, 0, 0), (0, 0, 0, 0, 1)):
            with self.assertRaises(FixtureError):
                decode_bulk_edge_stream_payload(struct.pack('<2BIHQ', *header))

    def test_led_trace_and_timed_pulse_use_fixture_uptime(self):
        state = {'uptime': 1_000_000, 'configs': [], 'resets': []}

        def handler(frame):
            state['uptime'] += 5_000
            if frame.msg_type == MsgType.GPIO_CONFIG_REQ:
                pin, mode, level = struct.unpack('<3B', frame.payload)
                state['configs'].append((pin, mode))
                return encode_frame(MsgType.GPIO_CONFIG_RSP, frame.seq, struct.pack('<4B', 0, pin, mode, 0))
            if frame.msg_type == MsgType.GPIO_READ_REQ:
                (mask,) = struct.unpack('<I', frame.payload)
                self.assertEqual(mask, 1 << 26)
                level = mask if (state['uptime'] // 50_000) % 2 else 0
                return encode_frame(MsgType.GPIO_READ_RSP, frame.seq, struct.pack('<BIQ', 0, level, state['uptime']))
            if frame.msg_type == MsgType.GET_CLOCK_REQ:
                return encode_frame(MsgType.GET_CLOCK_RSP, frame.seq,
                                    struct.pack('<BQI', 0, state['uptime'], 150000000))
            if frame.msg_type == MsgType.RESET_TARGET_REQ:
                target_id, action, pulse_ms, _ = struct.unpack('<BBHH', frame.payload)
                state['resets'].append((target_id, action, pulse_ms))
                return encode_frame(MsgType.RESET_TARGET_RSP, frame.seq, struct.pack('<3B', 0, target_id, 0))
            raise AssertionError(f'unexpected msg_type {frame.msg_type}')

        clock = {'now': 0.0}

        def sleep(dt):
            clock['now'] += dt

        def monotonic():
            clock['now'] += 0.001
            return clock['now']

        with FixtureClient(stream=FakeSerialStream(handler)) as client:
            samples = client.led_trace(26, 0.2, sleep=sleep, monotonic=monotonic)
            self.assertEqual(state['configs'], [(26, GpioMode.INPUT_HIZ)])
            self.assertGreater(len(samples), 20)
            self.assertEqual([t for t, _ in samples], sorted(t for t, _ in samples))
            self.assertEqual({level for _, level in samples}, {0, 1})
            before, after = client.timed_reset_pulse(2, pulse_ms=20)
            self.assertEqual(state['resets'], [(2, ResetAction.PULSE_RESET, 20)])
            self.assertLess(before, after)
            with self.assertRaises(ValueError):
                client.led_trace(26, 0)

    def test_hello_refuses_unknown_version_and_board_mismatch(self):
        for old in (1, 2):  # Fixture Protocol v3 has no backward compatibility.
            def bad_ver_handler(frame, old=old):
                return encode_frame(MsgType.HELLO_RSP, frame.seq, build_hello_payload(proto_ver=old))

            with FixtureClient(stream=FakeSerialStream(bad_ver_handler)) as client:
                with self.assertRaisesRegex(FixtureError, 'unsupported fixture protocol version'):
                    client.hello()

        def ok_handler(frame):
            return encode_frame(MsgType.HELLO_RSP, frame.seq, build_hello_payload())

        with FixtureClient(stream=FakeSerialStream(ok_handler)) as client:
            with self.assertRaisesRegex(FixtureError, 'board_id'):
                client.hello(expected_board_id='0000000000000000')

    def test_self_qual_returns_failed_measurements_on_err_qual_failed(self):
        def fail_qual_handler(frame):
            return encode_frame(MsgType.SELF_QUAL_RSP, frame.seq, build_self_qual_payload(overall_pass=False))

        with FixtureClient(stream=FakeSerialStream(fail_qual_handler)) as client:
            qual = client.self_qual()
        self.assertEqual(qual.status, Status.ERR_QUAL_FAILED)
        self.assertFalse(qual.overall_pass)
        self.assertFalse(qual.pwm[0].passed)

    def test_capture_expiry_clears_active_state_for_clean_close_and_restart(self):
        calls = []

        def handler(frame):
            calls.append(MsgType(frame.msg_type))
            if frame.msg_type == MsgType.CAPTURE_START_REQ:
                mask, _ = struct.unpack('<2B', frame.payload)
                return encode_frame(MsgType.CAPTURE_START_RSP, frame.seq, struct.pack('<2BQB', Status.OK, mask, 5000, 0))
            if frame.msg_type == MsgType.CAPTURE_READ_REQ:
                return encode_frame(MsgType.CAPTURE_READ_RSP, frame.seq, struct.pack('<B', Status.ERR_BUSY))
            if frame.msg_type == MsgType.CAPTURE_STOP_REQ:
                if calls.count(MsgType.CAPTURE_START_REQ) == 1:
                    return encode_frame(MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<B', Status.ERR_BUSY))
                summary = build_channel_summary(edges=0, cycles=0, period_sum=0, high_sum=0)
                return encode_frame(MsgType.CAPTURE_STOP_RSP, frame.seq, struct.pack('<BQB', Status.OK, 6000, 1) + summary)
            raise AssertionError(f'unexpected msg_type {frame.msg_type}')

        with FixtureClient(stream=FakeSerialStream(handler)) as client:
            client.capture_start(0x01, stream_bulk=True)
            with self.assertRaises(FixtureError) as ctx:
                client.capture_stop()
            self.assertEqual(ctx.exception.status, Status.ERR_BUSY)
            self.assertFalse(client._capture_active)

            # Restart works without ERR_BUSY on client state, and capture_read expiry also clears active state.
            client.capture_start(0x01)
            with self.assertRaises(FixtureError) as ctx2:
                client.capture_read(0x01)
            self.assertEqual(ctx2.exception.status, Status.ERR_BUSY)
            self.assertFalse(client._capture_active)

            client.capture_start(0x01)
            res = client.capture_stop()
            self.assertEqual(res.stop_uptime_us, 6000)

        self.assertEqual(calls.count(MsgType.CAPTURE_STOP_REQ), 2)


class FixtureReductionTest(unittest.TestCase):
    def test_verify_host_clock_60s_and_short_dev_window(self):
        s = ClockReading(uptime_us=1_000_000, sys_clk_hz=150_000_000, host_mid_s=100.0, rtt_s=0.002)
        e_ok = ClockReading(uptime_us=61_050_000, sys_clk_hz=150_000_000, host_mid_s=160.0, rtt_s=0.002)
        res = verify_host_clock(s, e_ok, min_window_s=60.0)
        self.assertLess(res['rel_err'], 0.005)

        # Wrong 125 vs 150 MHz assumption (~16.7% off) fails decisively.
        e_bad = ClockReading(uptime_us=51_000_000, sys_clk_hz=150_000_000, host_mid_s=160.0, rtt_s=0.002)
        with self.assertRaisesRegex(FixtureError, 'clock error'):
            verify_host_clock(s, e_bad, min_window_s=60.0)

        # Short 5s window dynamically accounts for USB CDC jitter while rejecting >1% clock errors.
        e_5s = ClockReading(uptime_us=6_025_000, sys_clk_hz=150_000_000, host_mid_s=105.0, rtt_s=0.015)
        res_5s = verify_host_clock(s, e_5s, min_window_s=5.0)
        self.assertGreater(res_5s['bound'], 0.005)
        with self.assertRaisesRegex(FixtureError, 'system clock'):
            verify_host_clock(s, ClockReading(61_000_000, 125_000_000, 160.0, 0.002))
        with self.assertRaisesRegex(FixtureError, 'inconclusive'):
            verify_host_clock(s, ClockReading(6_000_000, 150_000_000, 105.0, 0.2), min_window_s=5.0)

    def test_bracketed_clock_rejects_wrong_rate_and_wide_transport_window(self):
        start = (100_000, 70_000, 101_000)
        limits = dict(min_window_s=60.0, max_rel_err=0.005)
        end = (60_600_000, 60_570_000, 60_601_000)
        self.assertAlmostEqual(verify_bracketed_clock(start, end, **limits)['dt_target_s'], 60.5)
        for failed_end in ((60_600_000, 60_000_000, 60_601_000),
                           (60_600_000, 60_570_000, 61_000_000),
                           (60_600_000, 70_000, 60_601_000)):
            with self.subTest(end=failed_end), self.assertRaises(FixtureError):
                verify_bracketed_clock(start, failed_end, **limits)

    def test_signal_cleanup_attempts_capture_after_quad_stop_failure(self):
        client = FixtureClient(stream=FakeSerialStream(lambda _: None))
        client._quad_active = True
        client._capture_active = True
        with mock.patch.object(client, 'quad_stop', side_effect=FixtureError('quad stop uncertain')), \
                mock.patch.object(client, 'capture_stop') as stop_capture, \
                mock.patch.object(client, 'close') as close:
            with self.assertRaisesRegex(FixtureError, 'quad stop uncertain'):
                client.stop_signals()
        stop_capture.assert_called_once_with()
        close.assert_called_once_with()

    def test_measured_safety_cases_require_a_live_pwm_train(self):
        def train(start, periods):
            return [CapturedEdge(4, level, t + offset)
                    for t in range(start, start + periods * 200, 200)
                    for level, offset in ((1, 0), (0, 100))]

        common = dict(capture_tick_hz=1_000_000, capture_start_tick=0, expected_pwm_hz=5000)
        direction = [CapturedEdge(5, 1, 1_200), CapturedEdge(5, 0, 3_200), CapturedEdge(5, 1, 5_200)]
        segments = [train(start, 5) for start in (100, 2_100, 4_100, 6_100)]
        reversal = dict(common, min_zero_period_s=0.0002, initial_pwm_level=0)
        self.assertEqual(check_reversal_rule(sum(segments, []), direction, **reversal)['dir_transitions'], 3)
        for missing in ([], sum(segments[:-1], [])):
            with self.assertRaisesRegex(FixtureError, 'sustained'):
                check_reversal_rule(missing, direction, **reversal)

        disarm = dict(common, disarm_reply_ticks=(80_000, 82_000), observation_end_tick=390_000,
                      initial_level=0)
        self.assertAlmostEqual(check_disarm_to_safe(train(79_060, 6), **disarm), 0.00016)
        with self.assertRaisesRegex(FixtureError, 'already inactive'):
            check_disarm_to_safe(train(1_000, 5), **disarm)

        watchdog = dict(common, stimulus_tick=0, shutdown_tick=115_000, observation_end_tick=400_000)
        active, stray = measure_watchdog_active_window(train(1_000, 501), **watchdog)
        self.assertAlmostEqual(active, 0.1001)
        self.assertEqual(stray, 0)
        with self.assertRaisesRegex(FixtureError, 'sustained'):
            measure_watchdog_active_window(train(1_000, 1) + train(100_900, 1), **watchdog)

    def test_reversal_rule_and_safety_reducers(self):
        cap_hz = 30_000_000
        # 5 kHz PWM -> period = 6000 ticks (200 us).
        # Pulse 1: 0..3000, quiet low 3000..10000 (7000 ticks > 6000), DIR flips @ 10000, Pulse 2: 11000..14000.
        pwm = [
            CapturedEdge(0, 1, 0),
            CapturedEdge(0, 0, 3000),
            CapturedEdge(0, 1, 11000),
            CapturedEdge(0, 0, 14000),
        ]
        reversal = dict(capture_tick_hz=cap_hz, min_zero_period_s=0.0002, initial_pwm_level=0,
                        capture_start_tick=0)
        res = check_reversal_rule(pwm, [CapturedEdge(1, 1, 10000)], **reversal)
        self.assertEqual(res['dir_transitions'], 1)

        with self.assertRaisesRegex(FixtureError, 'while PWM high'):
            check_reversal_rule(pwm, [CapturedEdge(1, 1, 1500)], **reversal)

        with self.assertRaisesRegex(FixtureError, 'quiet gap'):
            check_reversal_rule(pwm, [CapturedEdge(1, 1, 5000)], **reversal)
        with self.assertRaisesRegex(FixtureError, 'quiet gap'):
            check_reversal_rule([], [CapturedEdge(1, 1, 1)], **reversal)
        with self.assertRaisesRegex(FixtureError, 'simultaneous'):
            check_reversal_rule(pwm, [CapturedEdge(1, 1, 3000)], **reversal)

        # Watchdog window: first rise @ 3000 (100 us), last fall @ 3_063_000 (102.1 ms) -> active 102.0 ms, 0 stray.
        wd_pwm = [CapturedEdge(0, 1, 3000), CapturedEdge(0, 0, 3_063_000)]
        watchdog = dict(capture_tick_hz=cap_hz, capture_start_tick=0, stimulus_tick=1,
                        shutdown_tick=3_100_000, observation_end_tick=9_100_000)
        active_s, stray = measure_watchdog_active_window(wd_pwm, **watchdog)
        self.assertAlmostEqual(active_s, 0.102)
        self.assertEqual(stray, 0)
        late = wd_pwm + [CapturedEdge(0, 1, 3_299_999), CapturedEdge(0, 0, 3_300_001)]
        self.assertEqual(measure_watchdog_active_window(late, **watchdog), (active_s, 2))

        # DISARM-to-safe within 10 ms bound.
        lat = check_disarm_to_safe(
            [CapturedEdge(0, 1, 3000), CapturedEdge(0, 0, 300000)], # last fall at 10.0 ms after capture start
            disarm_reply_ticks=(270_000, 270_010), capture_start_tick=0,
            observation_end_tick=7_000_000, initial_level=0,
            capture_tick_hz=cap_hz,
            max_latency_s=0.010,
        )
        self.assertAlmostEqual(lat, 0.001)
        with self.assertRaisesRegex(FixtureError, 'exceeds'):
            check_disarm_to_safe(
                [CapturedEdge(0, 1, 3000), CapturedEdge(0, 0, 700000)],
                disarm_reply_ticks=(270_000, 270_010), capture_start_tick=0,
                observation_end_tick=7_000_000, initial_level=0,
                capture_tick_hz=cap_hz,
                max_latency_s=0.010,
            )

        with self.assertRaisesRegex(FixtureError, '200 ms'):
            check_disarm_to_safe(pwm, disarm_reply_ticks=(13_000, 13_500), capture_start_tick=0,
                                 observation_end_tick=20_000, capture_tick_hz=cap_hz, initial_level=0)

        summary = summarize_edges(
            [CapturedEdge(0, 1, 0), CapturedEdge(0, 0, 1500), CapturedEdge(0, 1, 3000), CapturedEdge(0, 0, 4500), CapturedEdge(0, 1, 6000)],
            initial_level=0,
            capture_tick_hz=cap_hz,
        )
        self.assertEqual(summary['cycles'], 2)
        self.assertAlmostEqual(summary['avg_freq_hz'], 10000.0)
        self.assertAlmostEqual(summary['avg_duty'], 0.5)
        full_high_at_end = [CapturedEdge(0, i % 2 == 0, i * 5) for i in range(4)]
        self.assertAlmostEqual(summarize_edges(full_high_at_end, initial_level=0, capture_tick_hz=cap_hz)['avg_duty'], 0.5)


if __name__ == '__main__':
    unittest.main()
