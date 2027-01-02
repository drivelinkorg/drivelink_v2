"""`firmware find --port`, `firmware recover --port` and `firmware install --cable` of the CLI with a fake ROM loader.

fake_rom.py stands for the ESP32-S3 on the cable, and vdev for the firmware that runs on it. What they don't show, the
chip's own ROM and its boot, is in the QEMU cases of tools/qemu_s3.py.
"""
import argparse
import contextlib
import json
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import sys
import threading
import unittest
import zlib

from bench import Vdev
from bench.cases import run_cases
from fake_rom import C3, MAC, SECURE_BOOT, SECURE_DOWNLOAD, FakeBoard
from firmware_cli_integration import CHANNEL, NEXT, NOW, Cli, Site, kinds
from ota_fixture import ota_fixture
import sim_package
from update_integration import package_record

BOOTLOADER, TABLE, OTA_DATA, APP = 0x0, 0x8000, 0xF000, 0x20000
APP_BODY = APP + 0x1000     # written before the start of the app
SLOT_1 = 0x210000
NVS = 0x9000
OTHER_MAC = '348518ac12f1'


def entry(kind, subtype, offset, size, name):
    return struct.pack('<2sBBII16sI', b'\xaa\x50', kind, subtype, offset, size, name, 0)


def chosen(counter):
    """A sector of ota_data, as the firmware writes it after an update."""
    return struct.pack('<I20sII', counter, b'\xff' * 20, 2, zlib.crc32(struct.pack('<I', counter), 0xFFFFFFFF))


def partition_table():
    return (entry(1, 2, NVS, 0x6000, b'nvs') + entry(1, 0, OTA_DATA, 0x2000, b'otadata')
            + entry(0, 0x10, APP, 0x1F0000, b'ota_0') + entry(0, 0x11, SLOT_1, 0x1F0000, b'ota_1')).ljust(0xC00, b'\xff')


class Cable(Site):
    """The packages of a release with the parts that an S3 has in its flash."""

    def s3(self, version, image='esp32s3', *, board='esp32s3_devkit', needs=None, seed=77, size=40_000):
        ids = package_record.board(board)
        app = bytes(ota_fixture(seed, version, size, board_id=ids['id'], hwcaps_hash=self.hash, image=image))
        aux = 'aux' in board
        content = {'bootloader': b'\xe9boot' + version.encode() + bytes(9000), 'partition_table': partition_table()}
        if not aux:
            content['ota_data'] = b'\xff' * 0x2000
        content['app'] = app
        places = {'bootloader': BOOTLOADER, 'partition_table': TABLE, 'ota_data': OTA_DATA, 'app': APP}

        def record(full, files):
            for file in files:
                file['address'] = f'{places[file["role"]]:#010x}'
            return package_record.firmware(full, image=image, role='aux' if aux else 'main', mcu_name='esp32s3', boards=[board],
                                           methods=['serial_rom'] if aux else ['serial_rom', 'ota'], description='A test image', files=files,
                                           needs=needs, **({'bus': {'type': 'spi'}} if aux else {}))
        package = self.package(version, image, sim_package.package(version, content, record))
        self.parts[version, image] = {places[role]: data for role, data in content.items()}
        return package

    def __init__(self, folder, hwcaps_hash):
        super().__init__(folder)
        self.hash, self.parts = hwcaps_hash, {}
        self.env['DRIVELINK_TEST_PATIENCE_S'] = '20'


@contextlib.contextmanager
def setting(args, folder, *, app=NEXT):
    """The site, and a CLI without an endpoint. `site.device` is a vdev that runs the build of `app`, for after the cable."""
    with Vdev(args.vdev, state=Path(folder) / 'vdev') as vdev:
        cli = Cli(args.test_cli, vdev.endpoint)
        info = cli('info')
        site = Cable(folder, info['hwcaps_hash'])
        try:
            site.publish({NEXT: [site.s3(NEXT), site.s3(NEXT, 's3aux_spi', board='esp32s3_aux_devkit_spi', needs={'flash_mb': 16})],
                          NOW: [site.s3(NOW, seed=5)]})
            if app:
                image = Path(folder) / 'running.bin'
                image.write_bytes(site.parts[app, 'esp32s3'][APP])
                cli('ota-upload', image)
            site.device = vdev.endpoint
            yield site, Shell(args.test_cli, site.env)
        finally:
            site.server.stop()


class Shell(Cli):
    """The CLI without an endpoint: `firmware` commands that name a port."""

    def __init__(self, program, env):
        super().__init__(program, 'tcp://127.0.0.1:1', env=env)
        self.program = program

    def argv(self, *command):
        return [str(part) for part in (self.program, '--json', *command)]

    def _run(self, command, timeout):
        return subprocess.run(self.argv(*command), env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=timeout)


def recover(board, *more):
    return ('firmware', 'recover', '--port', board.endpoint, *CHANNEL, *more)


def on_board(board, parts):
    return all(board.flash[address:address + len(data)] == data for address, data in parts.items())


def blank(args, folder):
    """A blank board: only the plan without --yes, then the generic main with every part, in the right order."""
    with setting(args, folder) as (site, cli), FakeBoard(firmware=site.device) as board:
        asked = cli.last(*recover(board), code=2)
        assert asked['code'] == 'needs_yes' and kinds(asked['data']['plan']) == ['look', 'serial_rom'], asked
        assert not board.erased, 'the plan alone touches nothing'

        found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
        assert (found['board'], found['flash_mb'], found['psram'], found['blank']) == (MAC, 16, '', True), found
        assert 'unfinished' not in found and not board.erased, found

        done = cli.last(*recover(board), '--yes')
        parts = site.parts[NEXT, 'esp32s3']
        assert on_board(board, parts) and not board.problems, board.problems
        # The parts that are 0xFF there already are skipped: ota_data.
        assert board.begun == [APP_BODY, APP, BOOTLOADER, TABLE], board.begun
        assert set(board.rates) == {(921600, 0)}, board.rates
        assert done['plan']['version'] == NEXT and any('blank' in note for note in done['plan']['notes']), done
        assert 'answers with the build' in done['done'][0]['verified'], done
        phases = [progress['phase'] for progress in cli.progress]
        assert [phase for at, phase in enumerate(phases) if phase not in phases[:at]] == [
            'connect', 'download', 'compare', 'write', 'restart'], phases
        assert any('Press RESET' in progress.get('ask', '') for progress in cli.progress), cli.progress

        # Once more: everything is there, and nothing is written.
        board.begun.clear()
        cli.last(*recover(board), '--yes', '--board', ':'.join(MAC[i:i + 2] for i in range(0, 12, 2)).upper())
        assert not board.begun, board.begun
        plain = subprocess.run([args.test_cli, 'firmware', 'recover', '--port', board.endpoint, *CHANNEL, '--erase-all'], env=site.env,
                               capture_output=True, text=True, encoding='utf-8', timeout=30)
        assert plain.returncode == 2 and '1. Reset the board' in plain.stdout and 'saved configuration and its name' in plain.stdout, plain
    return 'a blank board'


def update_and_erase(args, folder):
    """The saved settings stay, the other slot too, and --erase-all clears both."""
    with setting(args, folder) as (site, cli):
        saved, other = b'settings' * 64, b'an older app' * 200
        old = {**site.parts[NOW, 'esp32s3'], NVS: saved, SLOT_1: other, OTA_DATA: chosen(1)}
        with FakeBoard(old, firmware=site.device) as board:
            found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
            assert (found['image'], found['firmware_version'], found['aux']) == ('esp32s3', NOW, False), found
            done = cli.last(*recover(board), '--yes')
            assert board.begun == [APP_BODY, APP, BOOTLOADER, OTA_DATA], 'the app first, the slot last, and the same table stays'
            assert on_board(board, {**site.parts[NEXT, 'esp32s3'], NVS: saved, SLOT_1: other}), 'the settings stay'
            assert 'stays' in done['plan']['steps'][-1]['erases'], done

            done = cli.last(*recover(board), '--erase-all', '--yes')
            assert on_board(board, {**site.parts[NEXT, 'esp32s3'], NVS: b'\xff' * len(saved), SLOT_1: b'\xff' * len(other)})
            assert 'name' in done['plan']['steps'][-1]['erases'], done
            assert [size for _, size in board.erased].count(1 << 20) == 16 and not board.problems, board.problems
        # The ROM loader reaches 16 MB, which has every part.
        with FakeBoard(old, firmware=site.device, flash_mb=32) as board:
            board.flash[20 << 20] = 7
            done = cli.last(*recover(board), '--erase-all', '--yes')
            assert on_board(board, {**site.parts[NEXT, 'esp32s3'], NVS: b'\xff' * len(saved)}) and not board.problems, board.problems
            assert "beyond 16 MB wasn't erased" in done['done'][0]['verified'] and board.flash[20 << 20] == 7, done
    return 'an update, and a full erase'


def kept_erase(args, folder):
    """A full erase is only done when it is asked for, whatever an installation before it was."""
    with setting(args, folder) as (site, cli):
        later = b'saved later' * 50
        with FakeBoard() as board:      # nobody presses RESET in time
            site.env['DRIVELINK_TEST_PATIENCE_S'] = '1'
            failed = cli.last(*recover(board), '--erase-all', '--yes', code=6)
            assert failed['code'] == 'unverified' and 'Everything is on the board' in failed['next'], failed
            site.env['DRIVELINK_TEST_PATIENCE_S'] = '20'
            found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
            assert 'unfinished' not in found and found['in_loader'], found
            board.flash[NVS:NVS + len(later)] = later
            board.firmware = site.device
            board.running = True
            cli.last(*recover(board), '--yes')
            assert on_board(board, {NVS: later}), 'the configuration is still there'
        with FakeBoard(firmware=site.device, cut=(APP_BODY, 1024)) as board:
            cli.last(*recover(board), '--erase-all', '--yes', code=3)
            board.flash[NVS:NVS + len(later)] = later
            planned = cli.last(*recover(board), code=2)['data']['plan']
            assert 'stays' in planned['steps'][-1]['erases'] and 'was cut on this board' in planned['steps'][-1]['text'], planned
            erased = len(board.erased)
            done = cli.last(*recover(board), '--yes')
            assert any('Ask for the full erase again' in note for note in done['plan']['notes']), done
            assert on_board(board, {**site.parts[NEXT, 'esp32s3'], NVS: later}) and 1 << 20 not in [size for _, size in board.erased[erased:]]
    return 'a full erase that was cut'


def cut_app(args, folder):
    """An app that was cut is none, also for a program that doesn't know of the installation."""
    with setting(args, folder) as (site, cli), FakeBoard(site.parts[NOW, 'esp32s3'], firmware=site.device, cut=(APP_BODY, 8192)) as board:
        cli.last(*recover(board), '--yes', code=3)
        found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
        assert found['blank'] and found['firmware_version'] == '', found
    return 'an app that was cut'


def refused(args, folder):
    """What ends before anything on the board changes."""
    with setting(args, folder, app=None) as (site, cli):
        site.publish({NEXT: [site.s3(NEXT), site.s3(NEXT, 'esp32s3-r8-xip', needs={'flash_mb': 16, 'psram': 'octal'})]})
        aux = site.s3(NEXT, 's3aux_spi', board='esp32s3_aux_devkit_spi', needs={'flash_mb': 16})
        assert aux
        for name, options, more, code, exit_code in (
                ('another chip', {'chip': C3}, (), 'other_chip', 5),
                ('secure boot', {'security': SECURE_BOOT}, (), 'secured', 5),
                ('secure download', {'security': SECURE_DOWNLOAD}, (), 'secured', 5),
                ('flash encryption', {'encryption': 1}, (), 'secured', 5),
                ('too little flash', {'flash_mb': 4, 'psram': 'octal'}, ('--image', 'esp32s3-r8-xip'), 'refused', 5),
                ('no PSRAM', {}, ('--image', 'esp32s3-r8-xip'), 'refused', 5),
                ('the wrong PSRAM', {'psram': 'quad'}, ('--image', 'esp32s3-r8-xip'), 'refused', 5),
                ('another board', {}, ('--board', OTHER_MAC), 'other_device', 5),
                ('no such image', {}, ('--image', 'esp32s4'), 'no_version', 5),
                ('no such version', {}, ('--version', '8.0.0'), 'no_version', 5),
                ('an aux on 4 MB', {'flash_mb': 4}, ('--file', site.folder / f's3aux_spi-{NEXT}.zip', '--trust-file'), 'refused', 5),
                ('an untrusted file', {}, ('--file', site.folder / f's3aux_spi-{NEXT}.zip'), 'needs_trust', 2)):
            with FakeBoard(**options) as board:
                failed = cli.last(*recover(board, *more), '--yes', code=exit_code)
                assert failed['code'] == code, (name, failed)
                assert not board.erased and not board.problems, (name, board.erased, board.problems)
        # A missed answer makes no other chip of a board, and no open one of a secured one.
        for missed in ((1,), (1, 2), (2,), (1, 3)):
            with FakeBoard(missed=missed) as board:
                found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
                assert found['board'] == MAC and board.security_asked > max(missed), (missed, found)
            with FakeBoard(missed=missed, security=SECURE_BOOT) as board:
                assert cli.last(*recover(board), '--yes', code=5)['code'] == 'secured' and not board.erased, missed
        single = site.folder / 'app.bin'
        single.write_bytes(site.parts[NEXT, 'esp32s3'][APP])
        with FakeBoard() as board:
            failed = cli.last(*recover(board), '--file', single, '--trust-file', '--yes', code=5)
            assert failed['code'] == 'refused' and 'package' in failed['error'], failed
            for wrong in (('--board', 'here'), ('--port',), ('--image', 'a', '--image', 'b'), ('--cable',), ('--file', single, '--version', NEXT)):
                assert cli.last(*recover(board), *wrong, code=2)['code'] == 'usage', wrong
        closed = board.endpoint
        assert cli.last('firmware', 'find', '--port', closed, code=3)['code'] == 'port'
        assert cli.last('firmware', 'recover', '--image', 'esp32s3', code=2)['code'] == 'usage'
        # The program that is shipped takes no TCP port.
        shipped = subprocess.run([args.cli, '--json', 'firmware', 'find', '--port', 'tcp://127.0.0.1:1'], capture_output=True, text=True, timeout=30)
        assert shipped.returncode == 3 and "isn't a serial port" in json.loads(shipped.stdout)['error'], shipped
    return 'refusals before anything is written'


def auxes(args, folder):
    """An S3 aux, which has no link: its MD5s are all that is checked."""
    with setting(args, folder, app=None) as (site, cli), FakeBoard() as board:
        done = cli.last(*recover(board), '--image', 's3aux_spi', '--version', NEXT, '--yes')
        assert on_board(board, site.parts[NEXT, 's3aux_spi']) and board.begun[0] == APP_BODY and not board.problems, board.problems
        assert 'main controller shows' in done['done'][0]['verified'], done
        found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
        assert found['aux'] and found['image'] == 's3aux_spi', found
        # Now it says what it is. The version is the user's business, and the plan says so.
        again = cli.last(*recover(board), '--yes')
        assert again['plan']['items'][0]['image'] == 's3aux_spi' and any('main controller' in note for note in again['plan']['notes']), again
        # The image of a main makes a main of it, with a note.
        plan = cli.last(*recover(board), '--image', 'esp32s3', code=2)['data']['plan']
        assert plan['verdict'] == 'fits_with_note', plan
    return 'an S3 aux'


def damaged_table(args, folder):
    """A partition table that points outside the flash doesn't keep a board from being recovered."""
    table = entry(0, 0x10, 0xFFFFF000, 0x1F0000, b'ota_0') + entry(1, 0, 0x7000000, 0x2000, b'otadata')
    with setting(args, folder) as (site, cli), FakeBoard({TABLE: table}, firmware=site.device) as board:
        found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
        assert found['blank'], found
        cli.last(*recover(board), '--yes')
        assert on_board(board, site.parts[NEXT, 'esp32s3']) and not board.problems, board.problems
    return 'a damaged partition table'


def faults(args, folder):
    """A part that is wrong is written once more, and a second time it ends. A lost port leaves a plan that completes it."""
    with setting(args, folder) as (site, cli):
        parts = site.parts[NEXT, 'esp32s3']
        with FakeBoard(firmware=site.device, wrong={APP: 1}) as board:
            cli.last(*recover(board), '--yes')
            assert board.begun[:3] == [APP_BODY, APP, APP] and on_board(board, parts), board.begun
        with FakeBoard(firmware=site.device, wrong={BOOTLOADER: 2}) as board:
            failed = cli.last(*recover(board), '--yes', code=6)
            assert failed['code'] == 'flash' and 'bootloader' in failed['error'] and 'install again' in failed['next'], failed
            assert board.begun.count(BOOTLOADER) == 2
            cli.last(*recover(board), '--yes')
            assert on_board(board, parts)
        with FakeBoard(site.parts[NOW, 'esp32s3'], firmware=site.device, lost_at_md5=True) as board:
            failed = cli.last(*recover(board), '--yes', code=3)
            assert failed['code'] == 'port' and 'may not start' not in failed['next'] and not board.erased, failed
            found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
            assert 'unfinished' not in found and found['firmware_version'] == NOW, found
        for address in (APP_BODY, APP, BOOTLOADER, TABLE, OTA_DATA):
            old = {**site.parts[NOW, 'esp32s3'], TABLE: b'another table'.ljust(0xC00, b'\0'), OTA_DATA: bytes(32)}
            with FakeBoard(old, firmware=site.device, cut=(address, 1024)) as board:
                failed = cli.last(*recover(board, '--image', 'esp32s3', '--version', NEXT), '--yes', code=3)
                assert failed['code'] == 'port' and 'install again' in failed['next'], failed
                found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
                assert found['unfinished'] == {'image': 'esp32s3', 'version': NEXT, 'from_file': False, 'erase_all': False}, found
                planned = cli.last(*recover(board), '--board', MAC, code=2)['data']['plan']
                assert planned['version'] == NEXT and any('began on this board' in note for note in planned['notes']), planned
                done = cli.last(*recover(board), '--yes')
                assert on_board(board, parts) and not board.problems, board.problems
                assert any('completes it' in note for note in done['plan']['notes']), done
                found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
                assert 'unfinished' not in found, found
    return 'wrong parts, and a port that is lost in each part'


def stopped(args, folder):
    """Ctrl+C in each part, or a program that is ended, on Windows: the plan is kept, and another run completes it."""
    with setting(args, folder) as (site, cli):
        parts = site.parts[NEXT, 'esp32s3']
        for address in (APP_BODY, APP, BOOTLOADER, TABLE, OTA_DATA):
            old = {TABLE: b'another table'.ljust(0xC00, b'\0'), OTA_DATA: bytes(32)}
            with FakeBoard(old, firmware=site.device, silent=(address,)) as board:
                reached = board.on_data_for(address)
                process = subprocess.Popen(cli.argv(*recover(board), '--yes'), env=site.env, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                assert reached.wait(60), 'the part is being written'
                if sys.platform == 'win32':
                    process.kill()
                else:
                    process.send_signal(signal.SIGINT)
                out, _ = process.communicate(timeout=30)
                assert process.returncode, 'it was stopped before the end'
                if sys.platform != 'win32':
                    last = json.loads(out.splitlines()[-1])
                    assert process.returncode == 6 and last['code'] == 'cancelled' and 'install again' in last['next'], last
                found, = cli.last('firmware', 'find', '--port', board.endpoint)['boards_in_loader']
                assert found['unfinished']['version'] == NEXT, found
                cli.last(*recover(board), '--yes')
                assert on_board(board, parts) and not board.problems, board.problems
        if sys.platform != 'win32':
            with FakeBoard() as board:      # everything is written, and it waits for the firmware
                process = subprocess.Popen(cli.argv(*recover(board), '--yes'), env=site.env, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                for line in process.stdout:
                    if '"restart"' in line:
                        process.send_signal(signal.SIGINT)
                        break
                last = json.loads(process.communicate(timeout=30)[0].splitlines()[-1])
                assert last['code'] == 'cancelled' and 'Everything is on the board' in last['next'], last
        # A kept file has to be named again.
        package = site.folder / f'esp32s3-{NEXT}.zip'
        with FakeBoard(firmware=site.device, cut=(APP_BODY, 1024)) as board:
            cli.last(*recover(board), '--file', package, '--trust-file', '--yes', code=3)
            failed = cli.last(*recover(board), '--yes', code=5)
            assert failed['code'] == 'no_version' and 'Name the file again' in failed['error'], failed
            cli.last(*recover(board), '--file', package, '--trust-file', '--yes')
    return 'a stop in each part'


def buttons(args, folder):
    """A board that only the user can get into its loader, one that nobody does, and one whose firmware doesn't answer."""
    with setting(args, folder) as (site, cli):
        with FakeBoard(firmware=site.device, ignored=12) as board:
            cli.last(*recover(board), '--yes')
            asks = [progress['ask'] for progress in cli.progress if 'ask' in progress]
            assert 'BOOT' in asks[0] and 'RESET' in asks[-1], cli.progress
        site.env['DRIVELINK_TEST_PATIENCE_S'] = '2'
        with FakeBoard(ignored=10 ** 6) as board:
            failed = cli.last('firmware', 'find', '--port', board.endpoint, code=4)
            assert failed['code'] == 'no_board' and 'BOOT' in failed['next'], failed
        with FakeBoard() as board:
            failed = cli.last(*recover(board), '--yes', code=6)
            assert failed['code'] == 'unverified' and on_board(board, site.parts[NEXT, 'esp32s3']), failed
    return 'the buttons of a board'


def pseudo_terminal(args, folder):
    """A serial port of Linux, without lines: one that another program or a session has, and one that goes away."""
    if sys.platform == 'win32':
        raise unittest.SkipTest('Windows has no pseudo-terminals for a serial port')
    import fcntl
    import pty
    import termios
    import tty
    with setting(args, folder) as (site, cli), FakeBoard(ignored=12) as board:
        host, device = pty.openpty()
        tty.setraw(device)
        name = os.ttyname(device)
        other = os.open(name, os.O_RDWR | os.O_NOCTTY)
        fcntl.flock(other, fcntl.LOCK_EX)
        failed = cli.last('firmware', 'find', '--port', name, code=3)
        assert failed['code'] == 'port' and 'another program' in failed['error'], failed
        rate = termios.tcgetattr(other)[4:6]
        assert termios.B921600 not in rate, 'the session has another rate'
        refused = subprocess.run([args.cli, '--endpoint', f'serial://{name}', 'info'], capture_output=True, text=True, timeout=30)
        assert refused.returncode == 3 and 'busy' in refused.stderr, refused
        assert termios.tcgetattr(other)[4:6] == rate, 'a session that is refused changes nothing at the port'
        disarm = subprocess.run([args.cli, '--endpoint', f'serial://{name}', '--timeout-ms', '300', 'disarm'], capture_output=True, text=True, timeout=30)
        assert 'busy' not in disarm.stderr, disarm
        os.close(other)
        # A session of ours has the port, such as the agent's or the app's.
        session = subprocess.Popen([args.cli, '--endpoint', f'serial://{name}', '--baud', '921600', '--timeout-ms', '20000', 'info'],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.read(host, 1)    # it asked, and waits
        failed = cli.last('firmware', 'find', '--port', name, code=3)
        assert failed['code'] == 'port' and 'another program' in failed['error'], failed
        session.kill()
        session.wait()
        termios.tcflush(host, termios.TCIOFLUSH)
        address, port = board.endpoint.removeprefix('tcp://').split(':')
        wire = socket.create_connection((address, int(port)))

        def relay(read, write):
            with contextlib.suppress(OSError):
                while data := read():
                    write(data)
        for ends in ((lambda: os.read(host, 4096), wire.sendall), (lambda: wire.recv(4096), lambda data: os.write(host, data))):
            threading.Thread(target=relay, args=ends, daemon=True).start()
        found, = cli.last('firmware', 'find', '--port', name)['boards_in_loader']
        assert found['board'] == MAC and found['port'] == f'serial://{name}', found
        assert termios.tcgetattr(device)[4] == termios.B115200, 'the rate of the ROM loader'
        reached = board.on_data_for(APP_BODY)
        process = subprocess.Popen(cli.argv('firmware', 'recover', '--port', name, *CHANNEL, '--yes'), env=site.env, text=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        assert reached.wait(60), 'the app is being written'
        assert termios.tcgetattr(device)[4] == termios.B921600, 'the rate for writing'
        wire.shutdown(socket.SHUT_RDWR)
        os.close(device)
        os.close(host)
        out, _ = process.communicate(timeout=30)
        last = json.loads(out.splitlines()[-1])
        assert process.returncode in (3, 6) and last['code'] in ('port', 'flash') and 'install again' in last['next'], last
    return 'a serial port that is in use, and one that goes away'


def over_its_link(args, folder):
    """`install --cable` of a device that answers: its backup over the link, then the cable. The other way stays the default."""
    with setting(args, folder) as (site, cli), Vdev(args.vdev, state=Path(folder) / 'old') as old:
        info = Cli(args.test_cli, old.endpoint)('info')
        with FakeBoard(site.parts[NOW, 'esp32s3'], firmware=old.endpoint, running=True, mac=info['device_id'], ignored=12) as board:
            device = Cli(args.test_cli, board.endpoint, env=site.env)
            assert kinds(device.last('firmware', 'check', *CHANNEL)['plan']) == ['download', 'backup', 'ota']
            plan = device.last('firmware', 'check', *CHANNEL, '--cable')['plan']
            assert kinds(plan) == ['download', 'backup', 'serial_rom'], plan
            # What answers afterwards is the vdev with the new build.
            install = subprocess.Popen(device.argv('firmware', 'install', *CHANNEL, '--cable', '--yes'), env=site.env, text=True,
                                       encoding='utf-8', stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            lines = []
            for line in install.stdout:
                lines.append(json.loads(line))
                if lines[-1].get('data', {}).get('progress', {}).get('phase') == 'connect':
                    board.firmware = site.device
            install.communicate(timeout=60)
            assert install.returncode == 0, lines[-1]
            assert [step['step'] for step in lines[-1]['data']['done']] == [1, 2] and len(site.backups()) == 1, lines[-1]
            assert on_board(board, site.parts[NEXT, 'esp32s3']) and not board.problems, board.problems
        # Another board on that port than the one that answered.
        with FakeBoard(site.parts[NOW, 'esp32s3'], firmware=old.endpoint, running=True, mac=OTHER_MAC, ignored=12) as board:
            device = Cli(args.test_cli, board.endpoint, env=site.env)
            failed = device.last('firmware', 'install', *CHANNEL, '--cable', '--yes', '--no-backup', code=5)
            assert failed['code'] == 'other_device' and not board.erased, failed
        # An update over the link makes an installation obsolete that was cut before.
        with FakeBoard(mac=info['device_id'], cut=(APP_BODY, 1024)) as board:
            cli.last(*recover(board), '--yes', code=3)
            assert list(Path(folder).rglob(f'{info["device_id"]}.json'))
            Cli(args.test_cli, old.endpoint, env=site.env).last('firmware', 'install', *CHANNEL, '--yes')
            assert not list(Path(folder).rglob(f'{info["device_id"]}.json'))
    return 'a cable for a device that answers'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cli', required=True)
    parser.add_argument('--test-cli', required=True)
    parser.add_argument('--vdev', required=True)
    args = parser.parse_args()
    os.environ.pop('DRIVELINK_TEST_PATIENCE_S', None)
    return run_cases((blank, update_and_erase, kept_erase, cut_app, refused, auxes, damaged_table, faults, stopped, buttons, pseudo_terminal,
                      over_its_link), args, 'drivelink-cable-')


if __name__ == '__main__':
    sys.exit(main())
