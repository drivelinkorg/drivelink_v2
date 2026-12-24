"""TEMPORARY (ci_gate G2): does vdev lose a REBOOT it accepted?

    reboots.py VDEV SECONDS COPIES

Each client sends REBOOT, closes as soon as it has read the reply, and asks a
new connection for the uptime. An uptime older than the request is a lost REBOOT.
"""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION, encode_frame  # noqa: E402


def request(sock, msg_type, response, payload):
    sock.sendall(encode_frame(msg_type, payload))
    data = bytearray()
    while True:
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionError('closed before the reply')
        data += chunk
        at = 0
        while (at := data.find(b'\xaa\xaa\xaa', at)) >= 0 and len(data) >= at + 7:
            length = struct.unpack_from('<H', data, at + 4)[0]
            if data[at + 3] == response and len(data) >= at + 9 + length and data[at + 8] == payload[1]:
                return bytes(data[at + 7:at + 7 + length])
            at += 1


def connect(port):
    until = time.monotonic() + 10
    while True:
        try:
            sock = socket.create_connection(('127.0.0.1', port), 5)
            sock.settimeout(5)
            return sock
        except OSError:
            if time.monotonic() > until:
                raise


def client(vdev, end, results):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        process = subprocess.Popen([vdev, '--port', '0', '--state', folder], text=True, stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL, env=dict(os.environ, DRIVELINK_VDEV_NO_SYNC='1'))
        total = lost = errors = 0
        try:
            port = int(process.stdout.readline().split()[1].rsplit(':', 1)[1])
            threading.Thread(target=process.stdout.read, daemon=True).start()
            time.sleep(.5)
            while time.monotonic() < end:
                try:
                    with connect(port) as sock:
                        sent = time.monotonic()
                        reply = request(sock, 0x01, 0x41, bytes([CORE_PROTOCOL_VERSION, 1, 1, 8]))
                        if reply[4]:
                            raise ConnectionError(f'REBOOT refused: {reply.hex()}')
                    with connect(port) as sock:
                        reply = request(sock, 0x23, 0x63, bytes([4, 2, 1]))
                        age = time.monotonic() - sent
                    uptime = struct.unpack_from('<Q', reply, len(HEAD) + 1)[0] / 1e6
                    total += 1
                    lost += uptime > age + .02
                except (OSError, ConnectionError) as error:
                    errors += 1
                    last = repr(error)
        finally:
            process.kill()
            process.wait()
        results.append((total, lost, errors, last if errors else ''))


HEAD = b'VSOR'  # version, sequence, op, result of a diag response

if __name__ == '__main__':
    vdev, seconds, copies = str(Path(sys.argv[1]).resolve()), float(sys.argv[2]), int(sys.argv[3])
    results = []
    # A process per client: Python's threads would take turns.
    if copies > 1:
        runs = [subprocess.Popen([sys.executable, __file__, vdev, str(seconds), '1'], stdout=subprocess.PIPE, text=True)
                for _ in range(copies)]
        for run in runs:
            results += [tuple(int(n) for n in line.split()[:3]) for line in run.communicate()[0].splitlines()[:1]]
        print(f'RESULT {copies} clients: {sum(r[1] for r in results)} of {sum(r[0] for r in results)} accepted REBOOTs '
              f'lost, {sum(r[2] for r in results)} errors', flush=True)
    else:
        client(vdev, time.monotonic() + seconds, results)
        print(*results[0], flush=True)
