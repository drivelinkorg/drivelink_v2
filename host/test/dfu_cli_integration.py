"""STM32 boards in their USB loader with the CLI: `firmware find`, `recover --port dfu`, `driver`, and `install --cable` of an H723.

drivelink-cli-test has a fake board in place of USB (fake_dfu_board.cpp), whose flash and state lie in a folder. vdev stands for an
H723 that runs. What they don't show, USB, the chips' own ROM and the driver of Windows, is in plans/hardware-checks/.
"""
import contextlib
import json
from pathlib import Path
import struct
import subprocess
import sys

from bench import Vdev
from cable_cli_integration import Shell, run
from firmware_cli_integration import CHANNEL, NEXT, NOW, Cli, Site, kinds
from package_f411 import installed_record
from update_integration import package_record

FLASH = 0x08000000
H723, F411, F411_I2C = 'stm32h723', 'f411_spi', 'f411_i2c'
SERIAL, OTHER = 'ABCDEF493035', '000000000001'
SPELLINGS = ('ABCDEF493035', 'abcdef493035', 'AB:CD:EF:49:30:35')
PLACES = {H723: {'loader': FLASH, 'app': 0x08020000}, F411: {'bootloader': FLASH, 'record': 0x08008000, 'app': 0x0800C000}}
PLACES[F411_I2C] = PLACES[F411]
BOARDS = {H723: 'weact_mini_stm32h723', F411: 'weact_blackpill_f411_aux_spi', F411_I2C: 'weact_blackpill_f411_aux_i2c'}
H723_V91 = '@Internal Flash   /0x08000000/16*128Kg'     # AN2606: what the first loader says of itself


def app_image(image, version, seed, size=150_001):
    """An app that the fake board starts: its vectors, its descriptor and, for an F411, the linker's build ID behind it."""
    data = bytearray((i * 7 + i // 251 + seed) & 255 for i in range(size))
    data[:8] = struct.pack('<II', 0x24001000, 0x08020301)
    elf = bytes([seed]) * 32
    mcu = package_record.mcu('stm32h723' if image == H723 else 'stm32f411')['id']
    descriptor = (b'DLAPP\0\r\n' + struct.pack('<BBHI', 2, mcu, package_record.board(BOARDS[image])['id'], 0) + version.encode().ljust(32, b'\0')
                  + elf[:8] + elf + image.encode().ljust(16, b'\0'))
    note = struct.pack('<III', 4, 20, 3) + b'GNU\0' + bytes([seed]) * 20
    data[512:512 + len(descriptor) + len(note)] = descriptor + note
    return bytes(data)


class Stm32Site(Site):
    """The packages of a release for both chips."""

    def __init__(self, folder):
        super().__init__(folder)
        self.parts = {}
        self.env['DRIVELINK_TEST_PATIENCE_S'] = '1'

    def stm32(self, image, version, seed):
        app, places = app_image(image, version, seed), PLACES[image]
        boot = bytes([seed + 100]) * 20_000
        content = {'loader': boot, 'app': app} if image == H723 else {'bootloader': boot, 'app': app, 'record': installed_record(app)}

        def record(full, files):
            for file in files:
                file['address'] = f'{places[file["role"]]:#010x}'
            aux = image != H723
            return package_record.firmware(full, image=image, role='aux' if aux else 'main', mcu_name='stm32f411' if aux else 'stm32h723',
                                           boards=[BOARDS[image]], methods=['dfu', 'aux_update', 'aux_recover'] if aux else ['dfu', 'ota'],
                                           description='A test image', files=files,
                                           **({'bus': {'type': 'spi'} if image == F411 else {'type': 'i2c', 'clock_hz': 400_000}} if aux else {'needs': {'loader_boot_abi': 2}}))
        self.parts[image, version] = {places[role]: data for role, data in content.items()}
        return self.package(version, image, content, record)


class Board:
    """The fake board of a folder, between two runs of the CLI."""

    def __init__(self, site, image, serial=SERIAL, **state):
        self.folder = site.folder / 'user/dfu'
        self.folder.mkdir(parents=True, exist_ok=True)
        for old in self.folder.iterdir():
            old.unlink()
        self.set(chip='h723' if image == H723 else 'f411', serial=serial, in_loader=True, **state)

    @property
    def state(self):
        file = self.folder / 'board.json'
        return json.loads(file.read_text(encoding='utf-8')) if file.exists() else {}

    def set(self, **change):
        (self.folder / 'board.json').write_text(json.dumps({**self.state, **change}), encoding='utf-8')

    def has(self, parts):
        flash = (self.folder / 'flash.bin').read_bytes()
        return all(flash[address - FLASH:address - FLASH + len(data)] == data for address, data in parts.items())


@contextlib.contextmanager
def setting(args, folder):
    site = Stm32Site(folder)
    try:
        site.publish({version: [site.stm32(H723, version, seed), site.stm32(F411, version, seed + 1)] for version, seed in ((NEXT, 20), (NOW, 10))})
        yield site, Shell(args.test_cli, site.env)
    finally:
        site.server.stop()


def recover(*more, port='dfu'):
    return ('firmware', 'recover', '--port', port, *CHANNEL, *more)


def find(cli):
    found, = cli.last('firmware', 'find', '--port', 'dfu')['boards_in_loader']
    return found


def blank(args, folder):
    """A blank board of each chip: it needs its image named, and only --yes writes it."""
    with setting(args, folder) as (site, cli):
        for image in (H723, F411):
            board = Board(site, image)
            found = find(cli)
            assert (found['port'], found['board'], found['blank'], found['needs_driver']) == (f'dfu://{SERIAL}', SERIAL.lower(), True, False), found
            unnamed = cli.last(*recover(), code=5)
            assert unnamed['code'] == 'no_version' and unnamed['error'].endswith(f': {image}'), unnamed
            assert cli.last(*recover('--yes'), code=5)['code'] == 'no_version'
            asked = cli.last(*recover('--image', image), code=2)
            assert asked['code'] == 'needs_yes' and kinds(asked['data']['plan']) == ['download', 'dfu'], asked
            assert board.state['erased'] == 0, 'the plan alone touches nothing'

            done = cli.last(*recover('--image', image, '--yes'))
            assert board.has(site.parts[image, NEXT]) and not board.state['in_loader'], board.state
            assert f'runs {NEXT}' in done['done'][0]['verified'], done
            # It runs now. In its loader again, it says what it has.
            board.set(in_loader=True)
            found = find(cli)
            assert (found['image'], found['firmware_version'], found['aux'], found['blank']) == (image, NEXT, image == F411, False), found
            assert 'unfinished' not in found, found
    return 'a blank board of each chip'


def update(args, folder):
    """A board that has DriveLink needs no image, and is found by its serial, in any spelling."""
    with setting(args, folder) as (site, cli):
        for image in (H723, F411):
            board = Board(site, image)
            cli.last(*recover('--image', image, '--version', NOW, '--yes'))
            board.set(in_loader=True)
            plan = cli.last(*recover(), code=2)['data']['plan']
            assert (plan['version'], plan['items'][0]['image']) == (NEXT, image), plan
            for name in SPELLINGS:
                plan = cli.last(*recover(port=f'dfu://{name}'), code=2)['data']['plan']
                assert kinds(plan) == ['download', 'dfu'], (name, plan)
                found, = cli.last('firmware', 'find', '--port', f'dfu://{name}')['boards_in_loader']
                assert found['port'] == f'dfu://{SERIAL}', found
            cli.last(*recover('--board', SPELLINGS[2], '--yes', port=f'dfu://{SPELLINGS[1]}'))
            assert board.has(site.parts[image, NEXT]), board.state
        # Files of the user's own.
        board.set(in_loader=True)
        package = site.folder / f'{F411}-{NOW}.zip'
        assert cli.last(*recover('--file', package, '--yes'), code=2)['code'] == 'needs_trust'
        cli.last(*recover('--file', package, '--trust-file', '--yes'))
        assert board.has(site.parts[F411, NOW])
        # The same board with its aux on the other bus: the file alone is refused, and so is one that isn't the named image.
        board.set(in_loader=True)
        site.stm32(F411_I2C, NEXT, 30)
        before, other = (board.folder / 'flash.bin').read_bytes(), site.folder / f'{F411_I2C}-{NEXT}.zip'
        for more in ((), ('--image', F411)):
            failed = cli.last(*recover('--file', other, '--trust-file', *more, '--yes'), code=5)
            assert failed['code'] == 'refused' and 'another version or file' in failed['next'] and (board.folder / 'flash.bin').read_bytes() == before, failed
        assert cli.last(*recover('--file', other, '--image', F411_I2C, '--yes'), code=2)['code'] == 'needs_trust'
        cli.last(*recover('--file', other, '--image', F411_I2C, '--trust-file', '--yes'))
        assert board.has(site.parts[F411_I2C, NEXT])
        plain = subprocess.run([args.test_cli, 'firmware', 'find'], env=site.env, capture_output=True, text=True, encoding='utf-8', timeout=30)
        assert plain.returncode == 0, plain
    return 'an update'


def cut(args, folder):
    """A cable that is pulled: the board says what began, and the same command completes it. A file has to be named again."""
    with setting(args, folder) as (site, cli):
        for image, cuts in ((H723, (60, 400, 900)), (F411, (60, 200, 300))):
            board = Board(site, image)
            cli.last(*recover('--image', image, '--version', NOW, '--yes'))
            began = 0
            for requests in cuts:
                board.set(in_loader=True, cut_after=requests)
                failed = cli.last(*recover('--image', image, '--version', NEXT, '--yes'), code=(3, 6))
                if board.state['erased'] == 0:
                    assert failed['code'] == 'port' and 'install again' not in failed['next'], failed
                    continue
                began += 1
                assert failed['code'] == 'port' and 'install again' in failed['next'], failed
                board.set(in_loader=True)
                found = find(cli)
                assert found['blank'], 'a cut board never looks complete'
                assert found['unfinished'] == {'image': image, 'version': NEXT, 'from_file': False, 'erase_all': False}
                plan = cli.last(*recover(), code=2)['data']['plan']
                assert plan['version'] == NEXT and any('completes it' in note for note in plan['notes']), plan
                cli.last(*recover('--yes'))
                assert board.has(site.parts[image, NEXT]), requests
                board.set(in_loader=True)
                assert 'unfinished' not in find(cli)
                cli.last(*recover('--version', NOW, '--yes'))
            assert began, 'a cut after the first change'
        board = Board(site, H723, cut_after=400)
        package = site.folder / f'{H723}-{NEXT}.zip'
        cli.last(*recover('--file', package, '--trust-file', '--yes'), code=3)
        assert board.state['erased'], board.state
        board.set(in_loader=True)
        failed = cli.last(*recover('--yes'), code=5)
        assert failed['code'] == 'no_version' and 'Name the file again' in failed['error'], failed
        cli.last(*recover('--file', package, '--trust-file', '--yes'))
        # Everything is written, but nothing answers.
        board = Board(site, H723, silent=True)
        failed = cli.last(*recover('--image', H723, '--yes'), code=6)
        assert failed['code'] == 'unverified' and 'Everything is on the board' in failed['next'], failed
        # It runs, but on trial, and a restart would undo the update.
        board = Board(site, H723, confirm_fails=10 ** 6)
        failed = cli.last(*recover('--image', H723, '--yes'), code=6)
        assert failed['code'] == 'held_back' and 'ota-confirm' in failed['next'] and 'RESET' not in failed['next'], failed
    return 'a cut installation'


def refused(args, folder):
    """What ends before anything on the board changes."""
    with setting(args, folder) as (site, cli):
        for name, image, state, more, code, exit_code in (
                ('an H723 with its first loader', H723, {'text': H723_V91, 'rom_id': 0x91}, ('--image', H723), 'other_chip', 5),
                ('an F401', F411, {'rom_id': 0xD1}, ('--image', F411), 'other_chip', 5),
                ('firmware of the other chip', F411, {}, ('--image', H723), 'refused', 5),
                ('another board than the named one', H723, {}, ('--image', H723, '--board', OTHER), 'other_device', 5),
                ('no such image', H723, {}, ('--image', 'stm32h724'), 'no_version', 5),
                ('no board', H723, {'in_loader': False}, ('--image', H723), 'no_board', 4)):
            board = Board(site, image)
            board.set(**state)
            failed = cli.last(*recover(*more, '--yes'), code=exit_code)
            assert failed['code'] == code, (name, failed)
            assert board.state['erased'] == 0, name
        Board(site, H723)
        assert cli.last(*recover('--image', H723, '--yes', port=f'dfu://{OTHER}'), code=4)['code'] == 'no_board'
        for port, more in (('dfu', ('--erase-all',)), ('dfu://COM3', ()), ('dfu://12', ())):
            assert cli.last(*recover(*more, port=port), code=2)['code'] == 'usage', (port, more)
        # A board that somebody puts into its loader in time.
        board = Board(site, F411)
        board.set(in_loader=False, appears_after=12)
        site.env['DRIVELINK_TEST_PATIENCE_S'] = '20'
        cli.last(*recover('--image', F411, '--yes'))
        assert any('BOOT0' in progress.get('ask', '') for progress in cli.progress), cli.progress
        assert board.has(site.parts[F411, NEXT])
    return 'refusals, and a board that comes late'


def driver(args, folder):
    """A board without a driver: the plan says it, and `recover` or `firmware driver` gives it, unless the user declines."""
    with setting(args, folder) as (site, cli):
        board = Board(site, H723, driver='missing')
        found = find(cli)
        assert found['needs_driver'] and found['port'] == f'dfu://{SERIAL}', found
        plan = cli.last(*recover('--image', H723), code=2)['data']['plan']
        assert kinds(plan) == ['driver', 'look', 'download', 'dfu'], plan
        asked = cli.last('firmware', 'driver', '--port', 'dfu', code=2)
        assert asked['code'] == 'needs_yes' and board.state['driver'] == 'missing', asked
        cli.last(*recover('--image', H723, '--yes'))
        assert any('administrator' in progress.get('ask', '') for progress in cli.progress), cli.progress
        assert board.state['driver'] == 'ready' and board.has(site.parts[H723, NEXT])
        board.set(in_loader=True, driver='missing')
        plain = subprocess.run([args.test_cli, 'firmware', 'driver', '--port', 'dfu', '--yes'], env=site.env, capture_output=True, text=True,
                               encoding='utf-8', timeout=30)
        assert plain.returncode == 0 and f'dfu://{SERIAL} driver' in plain.stderr, plain

        board = Board(site, F411, driver='declined')
        for command in (recover('--image', F411, '--yes'), ('firmware', 'driver', '--port', 'dfu', '--yes')):
            failed = cli.last(*command, code=5)
            assert failed['code'] == 'driver' and 'declined' in failed['error'] and board.state['erased'] == 0, failed
        board.set(driver='missing')
        for more in ((), ('--yes',)):
            failed = cli.last(*recover('--image', F411, '--board', OTHER, *more), code=5)
            assert failed['code'] == 'other_device' and board.state['driver'] == 'missing', failed
        assert cli.last(*recover('--board', OTHER, '--yes', port=f'dfu://{SERIAL}'), code=5)['code'] == 'other_device'
        cli.last('firmware', 'driver', '--port', f'dfu://{SPELLINGS[1]}', '--yes')
        assert board.state['driver'] == 'ready' and board.state['erased'] == 0
        cli.last('firmware', 'driver', '--port', 'dfu')     # it needs none
        board.set(driver='missing', rom_id=0xD1)     # a driver for a chip that DriveLink doesn't install on
        cli.last('firmware', 'driver', '--port', 'dfu', '--yes')
        assert board.state['driver'] == 'ready'
        for wrong in (('--port', 'COM3', '--yes'), ('--yes',), ('--port', 'dfu', '--yes', '--no-prompt')):
            assert cli.last('firmware', 'driver', *wrong, code=2)['code'] == 'usage', wrong
    return 'a board without a driver'


def over_its_link(args, folder):
    """`install --cable` of an H723 that runs: the backup over its link, its own way into the loader, and DFU."""
    with setting(args, folder) as (site, _), Vdev(args.vdev, '--board', BOARDS[H723], state=Path(folder) / 'vdev') as vdev:
        device = Cli(args.test_cli, vdev.endpoint, env=site.env)
        uid = bytes.fromhex(device('info')['device_id'])
        # As its ROM loader shows it (dfuSerial of host/update): the words of the chip's ID, the first and the last added.
        first, second, third = struct.unpack('<III', uid)
        serial = f'{(first + third) & 0xFFFFFFFF:08X}{second >> 16:04X}'
        board = Board(site, H723, serial=serial)
        board.set(in_loader=False, driver='ready')
        assert kinds(device.last('firmware', 'check', *CHANNEL)['plan'])[-1] != 'dfu', 'its link stays the usual way'
        plan = device.last('firmware', 'check', *CHANNEL, '--cable')['plan']
        assert kinds(plan) == ['download', 'backup', 'dfu'], plan
        done = device.last('firmware', 'install', *CHANNEL, '--cable', '--yes')
        assert vdev.wait_exit() == 87 and len(site.backups()) == 1, done
        assert board.has(site.parts[H723, NEXT]), board.state
        # Without a driver it waits in its loader, and the user has to know that.
        board.set(in_loader=False, driver='declined')
        erased = board.state['erased']
        vdev.restart('--board', BOARDS[H723])
        failed = Cli(args.test_cli, vdev.endpoint, env=site.env).last('firmware', 'install', *CHANNEL, '--cable', '--reinstall', '--yes', code=5)
        assert failed['code'] == 'driver' and 'Press NRST' in failed['error'] and board.state['in_loader'], failed
        assert erased and board.state['erased'] == 0, board.state
    return 'an H723 from its running firmware'


if __name__ == '__main__':
    sys.exit(run((blank, update, cut, refused, driver, over_its_link), __doc__, 'drivelink-dfu-'))
