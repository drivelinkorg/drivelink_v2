"""Frames read off a socket, for the checks that put a proxy between the CLI and a real vdev."""
from pathlib import Path
import socket
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import UartCommProto


def frames(source, stopped):
    """Yield (kind, body) of each frame until the peer closes or `stopped` is set. `source` needs a short timeout."""
    buffered = bytearray()
    while not stopped.is_set():
        try:
            chunk = source.recv(4096)
        except socket.timeout:
            continue
        if not chunk:
            return
        buffered.extend(chunk)
        while (frame := UartCommProto._scan(buffered)) is not None:
            yield frame
