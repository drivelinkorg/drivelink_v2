"""The raw smokes take baud rate and identity from the board adapter (hw_tests/D-66), on a fake port."""
from __future__ import annotations

import argparse
import importlib
import struct
import sys
from types import SimpleNamespace

import pytest

from bench.boards import ADAPTERS, adapter
from hil import test_core
import hil.test_uart_comm  # noqa: F401  (puts firmware/test/uart_comm on the path)
from protocol import UartCommProto, encode_frame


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


@pytest.fixture
def smoke(monkeypatch):
    """smoke_core_firmware on the fake port. pyserial needn't be installed."""
    monkeypatch.setitem(sys.modules, 'serial', SimpleNamespace(Serial=FakeSerial))
    monkeypatch.delitem(sys.modules, 'smoke_core_firmware', raising=False)
    yield importlib.import_module('smoke_core_firmware')
    sys.modules.pop('smoke_core_firmware', None)  # it holds the fake


def client(smoke, monkeypatch, expected, reported):
    monkeypatch.setattr(FakeSerial, 'opened', [])
    monkeypatch.setattr(FakeSerial, 'identity', reported)
    parser = argparse.ArgumentParser()
    smoke.add_link_args(parser)
    args = parser.parse_args(['--port', 'COM99', *expected])
    return smoke.Client(args.port, args.baud, args.identity)


@pytest.mark.parametrize('kind', ADAPTERS)
def test_a_smoke_accepts_the_board_of_its_adapter_only(smoke, monkeypatch, kind):
    board = adapter(kind)
    accepted = client(smoke, monkeypatch, board.raw_args(), board.identity)
    assert accepted.info()['image'] == board.identity.image
    assert FakeSerial.opened == [('COM99', board.raw_baud)]
    other = next(entry for entry in ADAPTERS.values() if entry is not board)
    with pytest.raises(AssertionError):
        client(smoke, monkeypatch, board.raw_args(), other.identity).info()


@pytest.mark.parametrize('kind', ADAPTERS)
def test_the_cases_pass_the_board_to_the_smokes(monkeypatch, kind):
    calls = []
    monkeypatch.setattr(test_core, 'run_uart_comm_script', lambda *args: calls.append(args))
    bench = SimpleNamespace(protocol_port='COM99', board=adapter(kind))
    test_core.test_smoke_safety_wdt(bench)
    test_core.test_smoke_protocol_firmware(bench)
    assert calls == [
        ('smoke_safety_firmware.py', '--port', 'COM99', *adapter(kind).raw_args(), '--bench', '--wdt'),
        ('smoke_protocol_firmware.py', '--port', 'COM99', '--baud', str(adapter(kind).raw_baud))]


def test_by_hand_a_smoke_expects_the_s3(smoke, monkeypatch):
    s3 = adapter('esp32s3')
    assert ['--baud', '921600', '--identity', smoke.S3_DEVKIT] == s3.raw_args()
    assert client(smoke, monkeypatch, [], s3.identity).info()['count'] == 0
