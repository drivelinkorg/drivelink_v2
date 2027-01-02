"""`firmware recover --port` with the real image, the chip's own ROM loader and its real boot, in QEMU.

    python3 cable_qemu_smoke.py blank|parts|settings|erase --cli CLI --package ZIP --flash FILE --port N --qemu JSON --loader JSON

tools/qemu_s3.py starts it (docs/qemu.md). It restarts QEMU by itself: TCP has no lines for BOOT and RESET, so a start in the
loader and a start of the firmware stand for the user's hand at the buttons, whenever the CLI asks for it.

    blank       A blank board. The installation is cut in the app, and another run completes it.
    parts       The same with a cut in the bootloader, the partition table and the choice of the slot. The saved name stays.
    settings    Other firmware that runs: the CLI asks for the buttons, updates it, and the saved name stays.
    erase       The same firmware with a full erase: the saved name is gone.
"""
import argparse
import contextlib
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zipfile

from bench import Device, wait_until
from fake_rom import FLASH_BEGIN, FLASH_DATA, unslip

ROOT = Path(__file__).resolve().parents[2]
NAME = 'KeepMe'
RUN_LIMIT_S = 200       # of one installation; it takes about 20 s
BOOT_LIMIT_S = 30


class Board:
    """An emulated ESP32-S3 behind a relay, which can cut the cable while a part is written."""

    def __init__(self, args):
        self.args, self.flash, self.process, self.cut, self.open = args, Path(args.flash), None, None, []
        self.server = socket.create_server(('127.0.0.1', 0))
        self.endpoint = f'tcp://127.0.0.1:{self.server.getsockname()[1]}'
        threading.Thread(target=self.accept, daemon=True).start()

    def start(self, loader):
        """A start with BOOT held, or without."""
        self.stop()
        self.process = subprocess.Popen([*json.loads(self.args.qemu), *(json.loads(self.args.loader) if loader else [])],
                                        stdin=subprocess.DEVNULL, stdout=sys.stderr, stderr=sys.stderr)
        wait_until(self.listens, 'QEMU to start', timeout=BOOT_LIMIT_S)
        if loader:
            time.sleep(1)   # the ROM reads the pins and prints its first lines

    def listens(self):
        assert self.process.poll() is None, f'QEMU ended with {self.process.returncode}'
        with contextlib.suppress(OSError):
            socket.create_connection(('127.0.0.1', self.args.port), 5).close()
            return True
        return False

    def stop(self):
        if self.process:
            self.process.terminate()
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.process = None

    def accept(self):
        while True:
            client, _ = self.server.accept()
            try:
                device = socket.create_connection(('127.0.0.1', self.args.port), 5)
            except OSError:
                client.close()
                continue
            for link in (client, device):
                link.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            for source, target, watch in ((client, device, True), (device, client, False)):
                threading.Thread(target=self.relay, args=(source, target, watch), daemon=True).start()

    def relay(self, source, target, watch):
        pending, part, blocks = b'', None, 0
        with contextlib.suppress(OSError):
            while data := source.recv(1 << 16):
                if watch and self.cut:
                    *packets, pending = (pending + data).split(b'\xc0')
                    for packet in map(unslip, filter(None, packets)):
                        if packet[1] == FLASH_BEGIN:
                            part, blocks = struct.unpack_from('<I', packet, 8 + 12)[0], 0
                        elif packet[1] == FLASH_DATA:
                            blocks += 1
                        if (part, blocks) == self.cut:
                            self.cut = None
                            break
                    if self.cut is None:
                        break
                target.sendall(data)
        for link in (source, target):
            with contextlib.suppress(OSError):
                link.shutdown(socket.SHUT_RDWR)
            link.close()


class Installer:
    def __init__(self, args, board, folder):
        self.args, self.board = args, board
        # No list of versions: the package is a file. Our public keys are as good as any, since nothing is signed here.
        self.env = {**os.environ, 'DRIVELINK_TEST_INDEX': 'http://127.0.0.1:1', 'DRIVELINK_TEST_PLAIN_HTTP': '1',
                    'DRIVELINK_TEST_KEYS': str(ROOT / 'packaging/channels/keys.json'), 'DRIVELINK_TEST_FOLDER': str(folder),
                    'DRIVELINK_TEST_PATIENCE_S': str(BOOT_LIMIT_S)}
        self.device = Device(args.cli, board.endpoint)
        with zipfile.ZipFile(args.package) as package:
            self.record = json.loads(package.read('package.json'))
            self.parts = {file['role']: (int(file['address'], 0), package.read(file['name']))
                          for file in self.record['files'] if file['role'] != 'merged'}

    def firmware(self, *command, code=0):
        """The last envelope. Presses the buttons when the CLI asks for it."""
        argv = [self.args.cli, '--json', 'firmware', *map(str, command)]
        began = time.monotonic()
        process = subprocess.Popen(argv, env=self.env, text=True, encoding='utf-8', stdout=subprocess.PIPE, stderr=sys.stderr)
        guard = threading.Timer(RUN_LIMIT_S, process.kill)
        guard.start()
        last, self.asked = None, []
        try:
            for line in process.stdout:
                last = json.loads(line)
                progress = last.get('data', {}).get('progress', {})
                if progress.get('ask') and progress['phase'] not in self.asked:
                    self.asked.append(progress['phase'])
                    self.board.start(loader=progress['phase'] == 'wait_for_loader')
            process.wait()
        finally:
            guard.cancel()
        print(f'{time.monotonic() - began:5.1f} s  {" ".join(argv[2:])} -> {process.returncode}', flush=True)
        assert process.returncode == code, (argv, process.returncode, last)
        return last

    def recover(self, *more, code=0):
        return self.firmware('recover', '--port', self.board.endpoint, '--file', self.args.package, '--trust-file', '--yes', *more, code=code)

    def found(self):
        found, = self.firmware('find', '--port', self.board.endpoint)['data']['boards_in_loader']
        return found

    def check_flash(self):
        """Only while nothing writes it: QEMU is stopped."""
        self.board.stop()
        flash = self.board.flash.read_bytes()
        for role, (address, data) in self.parts.items():
            if role != 'ota_data':      # the firmware writes it when it runs
                assert flash[address:address + len(data)] == data, f'the {role} at {address:#x} is another one'

    def check_runs(self):
        info = self.device('info')
        assert (info['image'], info['firmware_version']) == ('esp32s3', self.record['version']), info

    def damage(self, role):
        self.board.stop()
        address, data = self.parts[role]
        with self.board.flash.open('r+b') as flash:
            flash.seek(address)
            flash.write(bytes(value ^ 0x5A for value in data))


def answers(device):
    try:
        device('info')
    except AssertionError:
        return False
    return True


def saved_name(installer):
    installer.board.start(loader=False)
    wait_until(lambda: answers(installer.device), 'the firmware', timeout=BOOT_LIMIT_S)
    installer.device('name', NAME)
    installer.device('save')


def cut_and_complete(installer, role, blocks):
    """The cable is out after so many blocks of a part. What is kept of it lets another run complete the installation."""
    board = installer.board
    board.start(loader=True)
    # The start of the app is written last, on its own.
    board.cut = (installer.parts[role][0] + (0x1000 if role == 'app' else 0), blocks)
    failed = installer.recover(code=3)
    assert failed['code'] == 'port' and board.cut is None, failed
    board.start(loader=True)    # the user plugs it in again
    found = installer.found()
    assert found['unfinished']['version'] == installer.record['version'] and found['unfinished']['from_file'], found
    done = installer.recover()
    assert 'answers with the build' in done['data']['done'][0]['verified'] and installer.asked == ['restart'], (done, installer.asked)
    installer.check_runs()


def blank(installer):
    installer.board.start(loader=True)
    found = installer.found()
    assert found['blank'] and found['flash_mb'] == 4 and 'unfinished' not in found, found
    cut_and_complete(installer, 'app', 64)
    installer.check_flash()


def parts(installer):
    saved_name(installer)
    for role, blocks in (('bootloader', 8), ('partition_table', 1), ('ota_data', 4)):
        installer.damage(role)
        cut_and_complete(installer, role, blocks)
        name = installer.device('info')['name']
        assert name == NAME, f'after the cut in the {role} its name is {name!r}'
    installer.check_flash()


def settings(installer):
    saved_name(installer)
    before = installer.device('info')
    done = installer.recover()
    assert installer.asked == ['wait_for_loader', 'restart'], installer.asked
    assert done['data']['board']['image'] == before['image'] and done['data']['board']['board'] == before['device_id'], (done, before)
    installer.check_runs()
    after = installer.device('info')
    assert after['name'] == NAME and after['build_id'] != before['build_id'], (before, after)
    installer.check_flash()


def erase(installer):
    saved_name(installer)
    done = installer.recover('--erase-all')
    assert 'name' in done['data']['plan']['steps'][-1]['erases'], done
    installer.check_runs()
    assert installer.device('info')['name'] == '', 'the name is still there'
    installer.check_flash()


CASES = {'blank': blank, 'parts': parts, 'settings': settings, 'erase': erase}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('case', choices=CASES)
    for name in ('cli', 'package', 'flash', 'qemu', 'loader'):
        parser.add_argument(f'--{name}', required=True)
    parser.add_argument('--port', type=int, required=True, help='where QEMU listens')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='drivelink-cable-') as folder:
        board = Board(args)
        try:
            CASES[args.case](Installer(args, board, folder))
        finally:
            board.stop()
    print(f'{args.case} PASSED')
    return 0


if __name__ == '__main__':
    sys.exit(main())
