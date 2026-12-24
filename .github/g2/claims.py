"""TEMPORARY (ci_gate G2): how often does vdev's loop miss a change's claim window?

    claims.py VDEV CLI SECONDS CLIENTS BURNERS

Each client has a vdev with a 1 kHz loop, as the aux tests have, and sends
CMD_CONFIG over and over. Busy/Withdrawn means the loop did not run in time.
BURNERS normal-priority processes keep the CPUs busy, as the other tests do.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

from reboots import connect, request
from protocol import CORE_PROTOCOL_VERSION


def client(vdev, cli, seconds):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        env = dict(os.environ, DRIVELINK_VDEV_NO_SYNC='1', DRIVELINK_VDEV_TEST_PRIORITY='1')
        process = subprocess.Popen([vdev, '--port', '0', '--state', folder], text=True, stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL, env=env)
        total = withdrawn = other = 0
        worst = 0.0
        try:
            endpoint = process.stdout.readline().split()[1]
            port = int(endpoint.rsplit(':', 1)[1])
            threading.Thread(target=process.stdout.read, daemon=True).start()

            def call(*args):
                out = subprocess.run([cli, '--endpoint', endpoint, '--json', *args], capture_output=True, text=True,
                                     timeout=60, env=env).stdout
                return json.loads(out.splitlines()[0]).get('data')
            call('set', '5:0:1=1000')
            call('save')
            call('reboot')
            time.sleep(1)
            before = call('status')
            end, seq = time.monotonic() + seconds, 0
            with connect(port) as sock:
                sock.settimeout(20)
                while time.monotonic() < end:
                    seq = seq % 250 + 1
                    started = time.monotonic()
                    reply = request(sock, 0x01, 0x41, bytes([CORE_PROTOCOL_VERSION, seq, 5, 4, 0, 0, 0]))
                    worst = max(worst, time.monotonic() - started)
                    total += 1
                    withdrawn += reply[4] == 5 and reply[5] == 15
                    other += reply[4] != 0 and not (reply[4] == 5 and reply[5] == 15)
                    time.sleep(.002)
            after = call('status')
            missed = after['overruns'][0]['overruns'] - before['overruns'][0]['overruns']
            due = (after['timestamp_us'] - before['timestamp_us']) / 1000
        finally:
            process.kill()
            process.wait()
    print(total, withdrawn, other, missed, round(due), round(worst * 1000), flush=True)


if __name__ == '__main__':
    vdev, cli = (str(Path(p).resolve()) for p in sys.argv[1:3])
    seconds, clients, burners = float(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
    if clients == 1 and burners < 0:
        sys.exit(client(vdev, cli, seconds))
    burning = [subprocess.Popen([sys.executable, '-c', 'while True: pass']) for _ in range(burners)]
    runs = [subprocess.Popen([sys.executable, __file__, vdev, cli, str(seconds), '1', '-1'], stdout=subprocess.PIPE, text=True)
            for _ in range(clients)]
    rows = [[int(n) for n in run.communicate()[0].split()] for run in runs]
    for process in burning:
        process.kill()
    total, withdrawn, other, missed, due = (sum(row[i] for row in rows if row) for i in range(5))
    print(f'RESULT {clients} clients, {burners} burners: {withdrawn} of {total} changes withdrawn, {other} other refusals; '
          f'{missed} of {due} ticks missed ({100 * missed / max(1, due):.1f} %); slowest reply '
          f'{max(row[5] for row in rows if row)} ms; {sum(not row for row in rows)} clients failed', flush=True)
