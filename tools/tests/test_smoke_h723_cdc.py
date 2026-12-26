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
        import serial  # noqa: F401  (only whether it is there)
        from serial.tools import list_ports  # noqa: F401  (only whether it is there)
    except ImportError:  # The smoke only needs pyserial at run time.
        stub = types.ModuleType('serial')
        stub.Serial = object
        stub.SerialException = OSError
        stub.tools = types.ModuleType('serial.tools')
        stub.tools.list_ports = types.ModuleType('serial.tools.list_ports')
        sys.modules.update({'serial': stub, 'serial.tools': stub.tools,
                            'serial.tools.list_ports': stub.tools.list_ports})

import smoke_h723_cdc as smoke
from protocol import CORE_PROTOCOL_VERSION, UartCommProto, _FakeSerial, decode_task_stats, encode_frame


def status(arm_state=0):
    return encode_frame(smoke.STATUS_STREAM, struct.pack('<BBHQBBBBBB', CORE_PROTOCOL_VERSION, 0, 7, 123, arm_state, 0, 0, 3, 255, 0)
                        + b'\x00')


def diag_record(code=264):
    body = struct.pack('<QBBBHBiII', 5, 2, 0, 0xFF, code, 0, 0, 0, 0)
    return encode_frame(smoke.DIAG_EVENT, struct.pack('<BHBB', 4, 9, 1, 0) + body)


def time_reply(ident):
    return encode_frame(smoke.TIME_RESPONSE, struct.pack('<BHQQ', smoke.TIME_VERSION, ident, 10, 11))


class SmokeFramesTest(unittest.TestCase):
    def proto(self, data):
        return UartCommProto(_FakeSerial(data))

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


    def test_malformed_unsolicited_frames_fail(self):
        for msg_type, payload in (
            (smoke.STATUS_STREAM, bytes([CORE_PROTOCOL_VERSION]) + bytes(16) + bytes([8, 0])),
            (smoke.STATUS_STREAM, bytes(19)),
            (smoke.DIAG_EVENT, bytes([4, 0, 0, 1, 0])),
            (smoke.DIAG_EVENT, bytes([3, 0, 0, 4]) + bytes(13)),
            (smoke.CORE_EVENT, bytes([CORE_PROTOCOL_VERSION, 2])),
        ):
            with self.subTest(msg_type=msg_type, payload=payload), self.assertRaises(ValueError):
                smoke.Unsolicited().take(msg_type, payload)


class TaskStatsReferenceTest(unittest.TestCase):
    @staticmethod
    def body(rows):
        encoded = b''.join(struct.pack('<BBIbbbbb', kind, loop, 2048, -1, 0, 0, 0, 0)
                           for kind, loop in rows)
        return bytes([len(rows)]) + encoded + struct.pack('<III', 58112, 50688, 58000)

    def test_full_reply_with_sparse_loop_ids(self):
        rows = [(kind, 255) for kind in range(9) if kind != 6]
        rows += [(6, i * 3) for i in range(8)]
        decoded = decode_task_stats(self.body(rows))
        self.assertEqual(decoded['tasks'][-1]['loop'], 21)
        self.assertEqual(decoded['heap'], dict(free=58112, min_free=50688, largest_free=58000))

    def test_malformed_replies(self):
        cases = [
            self.body([(6, i) for i in range(9)]),
            self.body([(6, i) for i in range(17)]),
            self.body([(0, 255), (0, 255)]),
            self.body([(6, 10), (6, 10)]),
            self.body([(9, 255)]),
            self.body([(6, 255)]),
            self.body([])[:-1],
        ]
        for payload in cases:
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                decode_task_stats(payload)


class OpenCdcRetryTest(unittest.TestCase):
    def _patch_serial(self, fail_attempts):
        attempts = []
        sleeps = []
        orig_serial = smoke.serial.Serial
        orig_sleep = smoke.time.sleep

        class FakePort:
            def __init__(self, **_kwargs):
                self.port = None
                self.dtr = True

            def open(self):
                attempts.append(self.port)
                if len(attempts) <= fail_attempts:
                    raise smoke.serial.SerialException('FileNotFoundError(2)')

        smoke.serial.Serial = FakePort
        smoke.time.sleep = lambda dt: sleeps.append(dt)
        self.addCleanup(lambda: setattr(smoke.serial, 'Serial', orig_serial))
        self.addCleanup(lambda: setattr(smoke.time, 'sleep', orig_sleep))
        return attempts, sleeps

    def test_open_cdc_retries_transient_reopen_error(self):
        attempts, sleeps = self._patch_serial(fail_attempts=2)
        dev = smoke.open_cdc('COM10', retry_s=1.0, retry_delay_s=0.05)
        self.assertEqual(attempts, ['COM10', 'COM10', 'COM10'])
        self.assertEqual(sleeps, [0.05, 0.05])
        self.assertFalse(dev.dtr)

    def test_open_cdc_fails_immediately_when_retry_disabled(self):
        attempts, sleeps = self._patch_serial(fail_attempts=1)
        with self.assertRaises(smoke.serial.SerialException):
            smoke.open_cdc('COM10', retry_s=0.0)
        self.assertEqual(attempts, ['COM10'])
        self.assertEqual(sleeps, [])


if __name__ == '__main__':
    unittest.main()
