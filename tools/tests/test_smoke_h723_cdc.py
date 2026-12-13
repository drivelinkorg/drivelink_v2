"""The H723 CDC smoke's frame handling (firmware/test/uart_comm/smoke_h723_cdc.py), without a board."""
import struct
import sys
import types
import unittest
from pathlib import Path

UART_COMM = Path(__file__).resolve().parents[2] / 'firmware' / 'test' / 'uart_comm'
if str(UART_COMM) not in sys.path:
    sys.path.insert(0, str(UART_COMM))
if 'serial' not in sys.modules:
    try:
        import serial  # noqa: F401
        from serial.tools import list_ports  # noqa: F401
    except ImportError:  # The smoke only needs pyserial at run time.
        stub = types.ModuleType('serial')
        stub.Serial = object
        stub.tools = types.ModuleType('serial.tools')
        stub.tools.list_ports = types.ModuleType('serial.tools.list_ports')
        sys.modules.update({'serial': stub, 'serial.tools': stub.tools,
                            'serial.tools.list_ports': stub.tools.list_ports})

import smoke_h723_cdc as smoke  # noqa: E402
from protocol import UartCommProto, _FakeSerial, encode_frame  # noqa: E402


def status(arm_state=0):
    return encode_frame(smoke.STATUS_STREAM, struct.pack('<BBHQBBBBBB', 1, 0, 7, 123, arm_state, 0, 0, 3, 255, 0)
                        + b'\x00')


def diag_record(code=264):
    body = struct.pack('<QBBBHBiII', 5, 2, 0, 0xFF, code, 0, 0, 0, 0)
    return encode_frame(smoke.DIAG_EVENT, struct.pack('<BHBB', 4, 9, 1, 0) + body)


def time_reply(ident):
    return encode_frame(smoke.TIME_RESPONSE, struct.pack('<BHQQ', smoke.TIME_VERSION, ident, 10, 11))


class SmokeFramesTest(unittest.TestCase):
    def proto(self, data):
        return UartCommProto(_FakeSerial(data))  # type: ignore[arg-type]

    def test_status_and_diag_before_traffic_are_decoded_not_stale(self):
        seen = smoke.Unsolicited()
        smoke.drain_and_check_clean(self.proto(status() + diag_record() + status(1)), seen, window_s=0.05)
        self.assertEqual(seen.summary(), dict(status=2, arm_states=[0, 1], core_events=0, diag=[
            dict(sequence=9, kind='record', severity=2, source=0, instance=0xFF, code=264)]))

    def test_a_reply_before_traffic_is_stale(self):
        with self.assertRaisesRegex(ValueError, 'stale frame 0x42'):
            smoke.drain_and_check_clean(self.proto(status() + time_reply(1)), smoke.Unsolicited(), window_s=0.05)

    def test_stray_bytes_before_traffic_are_stale(self):
        with self.assertRaisesRegex(ValueError, 'stale incoming bytes'):
            smoke.drain_and_check_clean(self.proto(b'\x01\x02\x03'), smoke.Unsolicited(), window_s=0.05)

    def test_a_frame_still_arriving_is_not_stray(self):
        smoke.drain_and_check_clean(self.proto(status() + status()[:6]), smoke.Unsolicited(), window_s=0.05)

    def test_replies_are_found_among_unsolicited_frames(self):
        seen = smoke.Unsolicited()
        proto = self.proto(status() + diag_record() + time_reply(0x8000))
        payload = smoke.read_expected(proto, seen, smoke.TIME_RESPONSE, 0.2)
        self.assertEqual(struct.unpack('<BHQQ', payload)[1], 0x8000)
        self.assertEqual((seen.status, len(seen.diag)), (1, 1))

    def test_another_reply_among_the_pings_fails(self):
        proto = self.proto(encode_frame(0x41, b'\x00') + time_reply(0x8000))
        with self.assertRaisesRegex(ValueError, 'unexpected frame 0x41'):
            smoke.read_expected(proto, smoke.Unsolicited(), smoke.TIME_RESPONSE, 0.2)

    def test_short_status_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'short status'):
            smoke.Unsolicited().take(smoke.STATUS_STREAM, b'\x01' * 5)


if __name__ == '__main__':
    unittest.main()
