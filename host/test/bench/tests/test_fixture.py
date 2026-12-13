"""Offline tests for bench.fixture (COBS, CRC-16, protocol v1 codec, and FixtureClient)."""
import struct
import unittest

from bench.fixture import (
    Capability,
    ChannelKind,
    ChannelRole,
    FixtureClient,
    FixtureError,
    MsgType,
    PROTO_VERSION,
    REBOOT_TO_BOOTSEL_MAGIC,
    ResetAction,
    Status,
    cobs_decode,
    cobs_encode,
    crc16_ccitt,
    decode_frame,
    encode_frame,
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
    capabilities: int = Capability.RESET_LINES | Capability.SELF_QUAL | Capability.REBOOT_BOOTSEL,
    board_id: bytes = bytes.fromhex('4bda4c051b115dbb'),
    fw_version: str = '0.3.2+gtest',
    channels: tuple[tuple[int, int, int, int], ...] = (
        (ChannelRole.LOOP_TX0, ChannelKind.SELF_QUAL_TX, 0, 0xFF),
        (ChannelRole.MAIN_EN, ChannelKind.RESET_OD, 18, 0xFF),
    ),
) -> bytes:
    fw_bytes = fw_version.encode('utf-8')
    out = bytearray(
        struct.pack('<BHII8sB', status, proto_ver, sys_clk_hz, capabilities, board_id, len(fw_bytes))
    )
    out.extend(fw_bytes)
    out.append(len(channels))
    for role, kind, pin_a, pin_b in channels:
        out.extend(struct.pack('<4B', role, kind, pin_a, pin_b))
    return bytes(out)


def build_self_qual_payload(*, overall_pass: bool = True) -> bytes:
    status = Status.OK if overall_pass else Status.ERR_QUAL_FAILED
    out = bytearray(struct.pack('<3B', status, int(overall_pass), 3))
    pwm_rows = (
        (1000, 500000, 150000, 75000, 16, int(overall_pass)),
        (20000, 250000, 7500, 1875, 48, 1),
        (100000, 750000, 1500, 1125, 96, 1),
    )
    for row in pwm_rows:
        out.extend(struct.pack('<5IB', *row))
    out.append(2)
    quad_rows = (
        (1000, 24, 600000, 150000, 1, int(overall_pass)),
        (50000, 200, 12000, 3000, -1, 1),
    )
    for row in quad_rows:
        out.extend(struct.pack('<4IbB', *row))
    return bytes(out)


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


class FixtureClientTest(unittest.TestCase):
    def test_hello_reset_self_qual_bootsel_and_bulk_demux(self):
        seen_bulk = []
        seen_bootsel_magic = []

        def handler(frame):
            if frame.msg_type == MsgType.HELLO_REQ:
                # Prepend an unsolicited bulk stream frame before the control response.
                bulk = encode_frame(MsgType.BULK_EDGE_STREAM, 77, b'\xAA\xBB')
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
            self.assertEqual(info.proto_ver, 1)
            self.assertEqual(info.sys_clk_hz, 150000000)
            self.assertEqual(info.board_id, '4bda4c051b115dbb')
            self.assertEqual(info.fw_version, '0.3.2+gtest')
            self.assertEqual(len(info.channels), 2)
            self.assertEqual(len(seen_bulk), 1)
            self.assertEqual(seen_bulk[0].msg_type, MsgType.BULK_EDGE_STREAM)
            self.assertEqual(seen_bulk[0].payload, b'\xAA\xBB')

            rst = client.reset_target(0, ResetAction.HOLD_RESET)
            self.assertTrue(rst.en_low)
            self.assertFalse(rst.boot_low)

            qual = client.self_qual()
            self.assertTrue(qual.overall_pass)
            self.assertEqual(len(qual.pwm), 3)
            self.assertEqual(len(qual.quad), 2)
            self.assertEqual(qual.to_dict()['pwm'][2]['target_hz'], 100000)

            client.reboot_to_bootsel()
            self.assertEqual(seen_bootsel_magic, [REBOOT_TO_BOOTSEL_MAGIC])

    def test_hello_refuses_unknown_version_and_board_mismatch(self):
        def bad_ver_handler(frame):
            return encode_frame(MsgType.HELLO_RSP, frame.seq, build_hello_payload(proto_ver=2))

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


if __name__ == '__main__':
    unittest.main()
