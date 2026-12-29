"""A connection to vdev that sends and reads single frames, for what the CLI cannot send."""
from __future__ import annotations

from pathlib import Path
import socket
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION, UartCommProto, encode_frame

CORE_COMMAND, CORE_RESPONSE = 0x01, 0x41
DIAG_EVENT = 0xC0


def core_request(seq, family, op, body=b''):
    """The frame of a core command, for send()."""
    return CORE_COMMAND, bytes([CORE_PROTOCOL_VERSION, seq, family, op]) + body


class RawConnection:
    in_waiting = 0  # with read(), what UartCommProto needs of a serial port

    def __init__(self, endpoint):
        address, port = endpoint.removeprefix('tcp://').rsplit(':', 1)
        self._socket = socket.create_connection((address, int(port)), timeout=3)
        self._decoder = UartCommProto(self)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self._socket.close()

    def read(self, size):
        return self._socket.recv(size)

    def send(self, *frames):
        """Send (kind, payload) frames in one write, so vdev reads them in this order without a gap."""
        self.send_bytes(b''.join(encode_frame(kind, payload) for kind, payload in frames))

    def send_bytes(self, data):
        """Send bytes as they are, for a frame that is broken on purpose."""
        self._socket.sendall(data)

    def reply(self, kind, timeout=5):
        """The payload of the next frame of `kind`."""
        deadline = time.monotonic() + timeout
        while (remaining := deadline - time.monotonic()) > 0:
            received, payload = self._decoder.read_frame(remaining)
            if received == kind:
                return payload
        raise AssertionError(f'no frame of type {kind:#x} within {timeout} s')

    def answers(self, count, timeout):
        """The next `count` answers to core commands as (sequence, result, detail); fewer after `timeout` s."""
        found = []
        deadline = time.monotonic() + timeout
        while len(found) < count and (remaining := deadline - time.monotonic()) > 0:
            try:
                kind, payload = self._decoder.read_frame(remaining)
            except TimeoutError:
                break
            if kind == CORE_RESPONSE:
                found.append((payload[1], payload[4], payload[5]))
        return found
