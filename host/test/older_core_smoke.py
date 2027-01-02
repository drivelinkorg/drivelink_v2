"""The update of a real device from a release with an older core version: v0.3.2, which speaks v12.

Runs in QEMU (tools/qemu_s3.py, `older`), or on a bare ESP32-S3 with that release and its partition table, which
is installed over the UART. No motor or IMU may be connected: it configures both. It ends with the candidate confirmed.

1. In the old protocol, saves a name, a motor with changed parameters and a BNO055.
2. Updates with the CLI. The motor keeps its parameters, but it has no hardware units yet, which current firmware asks
   for (multi_controller/D-87). So the confirm is held back, and a reset brings the old image back with all of it.
3. Removes the motor in the old protocol and updates again. This time the CLI confirms.

The BNO055 fails on both images, because there is none. So step 3 also shows that a module which had already failed
doesn't hold back the confirm. That a working one does is shown on vdev (older_core_integration.py).
"""
import argparse
from pathlib import Path
import socket
import struct
import sys
import time

from bench import Device
from bench.ota_return import reboot

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION, UartCommProto, encode_frame

OLDER = 12
NAME = 'KeepMe'
COMMAND, RESPONSE = 0x01, 0x41
CONTROL, SENSOR = 0, 1              # the loops of the factory layout
PID, MOTOR, ENCODER, IMU = 0x20, 0x21, 0x22, 0x30
RUNNING, FAILED, INVALID, DEPENDENCY_MISSING = range(4)     # states of an instance
UPLOAD_TIMEOUT_S = 240
# (type, item): (value, whether it is a float). The instance is always 0.
WIRING = {(MOTOR, 1): 4, (MOTOR, 2): 5, (ENCODER, 1): 6, (ENCODER, 2): 7, (PID, 1): MOTOR << 8, (PID, 2): ENCODER << 8}
SENSOR_PINS = {(IMU, 1): 8, (IMU, 2): 9}
CHANGED = {(PID, 0x20): .25, (PID, 0x21): 1.5, (MOTOR, 4): .5}     # vel.kp, vel.ki, duty_limit


def slot(value):
    return struct.pack('<f' if isinstance(value, float) else '<I', value)


class OlderCore:
    """What the CLI won't do with such a device: change its configuration. Speaks core v12 over TCP."""

    def __init__(self, endpoint):
        host, port = endpoint.removeprefix('tcp://').split(':')
        self.link = socket.create_connection((host, int(port)), 10)
        self.link.settimeout(.2)
        self.received = bytearray()
        self.seq = 0

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.link.close()

    def ask(self, family, op, body=b'', timeout=20):
        """The body of an accepted reply."""
        self.seq = (self.seq + 1) & 0xFF
        self.link.sendall(encode_frame(COMMAND, bytes((OLDER, self.seq, family, op)) + body))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            while (frame := UartCommProto._scan(self.received)) is not None:
                kind, payload = frame
                if kind == RESPONSE and payload[1:4] == bytes((self.seq, family, op)):
                    assert payload[0] == OLDER and payload[4] in (0, 8), (family, op, bytes(payload))     # Ok, PendingReboot
                    return bytes(payload[6:])
            try:
                self.received += self.link.recv(4096)
            except TimeoutError:
                pass
        raise AssertionError(f'no answer to family {family} op {op}')

    def add(self, type_id, loop, label):
        assert self.ask(2, 2, bytes((type_id, loop, len(label))) + label.encode()) == b'\0'

    def set(self, values):
        entries = (struct.pack('<BBH', type_id, 0, item) + slot(value) for (type_id, item), value in values.items())
        applied = self.ask(4, 2, bytes((len(values),)) + b''.join(entries))
        assert applied[1:] == b''.join(map(slot, values.values())), applied

    def get(self, values):
        refs = (struct.pack('<BBH', type_id, 0, item) for type_id, item in values)
        return self.ask(4, 1, bytes((len(values),)) + b''.join(refs))[1:]


def configure(cli, endpoint):
    with OlderCore(endpoint) as old:
        for type_id, loop, label in ((MOTOR, CONTROL, 'motor'), (ENCODER, CONTROL, 'encoder'), (PID, CONTROL, 'wheel'), (IMU, SENSOR, 'imu')):
            old.add(type_id, loop, label)
        old.set(WIRING)
        old.set(SENSOR_PINS)
        old.ask(1, 10, bytes((len(NAME),)) + NAME.encode())
        old.ask(1, 5)
    reboot(cli)
    with OlderCore(endpoint) as old:
        old.set(CHANGED)
        old.ask(1, 5)
    reboot(cli)


def check_older(cli, endpoint, elf):
    info, status = cli('info'), cli('ota-status')
    assert info['protocol_version'] == OLDER and info['update_only'] and info['name'] == NAME and info['flags'] & 4, info
    assert status['elf_sha256'] == elf and not status['pending_confirm'] and status['state'] == 0, status
    with OlderCore(endpoint) as old:
        assert old.get(CHANGED) == b''.join(map(slot, CHANGED.values()))


def check_updated(cli, **states):
    info = cli('info')
    assert info['protocol_version'] == CORE_PROTOCOL_VERSION and info['name'] == NAME and info['flags'] & 4, info
    found = {instance['label']: instance['state'] for instance in cli('instances')}
    assert found == {'control': RUNNING, 'sensor': RUNNING, 'imu': FAILED, **states}, found


def run(cli_path, endpoint, candidate):
    cli = Device(cli_path, endpoint)
    assert cli('info')['protocol_version'] == OLDER
    elf = cli('ota-status')['elf_sha256']
    configure(cli, endpoint)
    check_older(cli, endpoint, elf)
    for command in (['arm'], ['revert'], ['set', '0:0:3=1'], ['instances']):
        assert 'only a firmware update is possible' in cli(*command, code=6)['error'], command
    cli('disarm')

    held = cli('ota-upload', candidate, timeout=UPLOAD_TIMEOUT_S, code=6)
    assert 'invalidated the saved layout' in held['error'] and 'ota-confirm' in held['error'], held
    assert cli('ota-status')['pending_confirm']
    check_updated(cli, motor=INVALID, encoder=INVALID, wheel=DEPENDENCY_MISSING)
    assert cli('get', *(f'{type_id}:0:{item}' for type_id, item in CHANGED))['typed_values'] == list(CHANGED.values())
    reboot(cli)
    check_older(cli, endpoint, elf)
    print('PASS a motor without units holds back the confirm, and a reset brings the old image back', flush=True)

    with OlderCore(endpoint) as old:
        for type_id in (PID, MOTOR, ENCODER):       # what refers to others first
            old.ask(2, 3, bytes((type_id, 0)))
        old.ask(1, 5)
    reboot(cli)
    confirmed = cli('ota-upload', candidate, timeout=UPLOAD_TIMEOUT_S)
    assert confirmed['confirmed'] and 'BNO055' in confirmed['older_warning'], confirmed
    assert not reboot(cli)['pending_confirm']
    check_updated(cli)
    print('PASS updated and confirmed, and still so after another reset', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cli', required=True)
    parser.add_argument('--endpoint', required=True)
    parser.add_argument('--candidate', required=True)
    args = parser.parse_args()
    run(args.cli, args.endpoint, args.candidate)
