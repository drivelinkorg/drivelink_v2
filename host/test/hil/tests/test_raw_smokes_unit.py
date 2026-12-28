"""The raw smokes take baud rate and identity from the board adapter (hw_tests/D-66), on a fake port."""
from __future__ import annotations

import argparse
import struct

import pytest

from bench.boards import ADAPTERS, adapter
import hil.test_uart_comm  # noqa: F401  (puts firmware/test/uart_comm on the path)
from protocol import UartCommProto, encode_frame
import smoke_core_firmware


def get_info(identity):
    """GET_INFO's reply body of a board without loops, as docs/protocol/core.md lays it out."""
    image = identity.image.encode()
    return (b'\0' + struct.pack('<H', 0) * 2 + struct.pack('<IIHBB', 1, 2, 3, 0, 4) + b'\0'
            + b'\x06' + bytes(6) + b'\0' + struct.pack('<I', 0)
            + struct.pack('<BBHIB', identity.mcu, identity.cores, identity.board, 7, identity.transport)
            + bytes((len(image),)) + image + b'\0')


class FakeSerial:
    """Answers every request with GET_INFO of `identity`."""

    opened = []
    identity = None

    def __init__(self, port, baud, timeout):
        self.opened.append((port, baud))
        self.received = bytearray()

    @property
    def in_waiting(self):
        return len(self.received)

    def write(self, data):
        _, request = UartCommProto._scan(bytearray(data))
        self.received += encode_frame(0x41, request[:4] + b'\0\0' + get_info(self.identity))

    def read(self, size):
        data = bytes(self.received[:size])
        del self.received[:size]
        return data


def client(monkeypatch, expected, reported):
    monkeypatch.setattr(smoke_core_firmware.serial, 'Serial', FakeSerial)
    monkeypatch.setattr(FakeSerial, 'opened', [])
    monkeypatch.setattr(FakeSerial, 'identity', reported)
    parser = argparse.ArgumentParser()
    smoke_core_firmware.add_link_args(parser)
    args = parser.parse_args(['--port', 'COM99', *expected])
    return smoke_core_firmware.Client(args.port, args.baud, args.identity)


@pytest.mark.parametrize('kind', ADAPTERS)
def test_a_smoke_accepts_the_board_of_its_adapter_only(monkeypatch, kind):
    board = adapter(kind)
    accepted = client(monkeypatch, board.raw_args(), board.identity)
    assert accepted.info()['image'] == board.identity.image
    assert FakeSerial.opened == [('COM99', board.raw_baud)]
    other = next(entry for entry in ADAPTERS.values() if entry is not board)
    with pytest.raises(AssertionError):
        client(monkeypatch, board.raw_args(), other.identity).info()


def test_by_hand_a_smoke_expects_the_s3(monkeypatch):
    s3 = adapter('esp32s3')
    assert ['--baud', '921600', '--identity', smoke_core_firmware.S3_DEVKIT] == s3.raw_args()
    assert client(monkeypatch, [], s3.identity).info()['count'] == 0
