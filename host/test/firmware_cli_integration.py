"""`versions` and the `firmware` commands of the CLI on vdev, with a signed index and packages on a local server.

drivelink-cli-test takes the index, its keys and its folders from the environment; drivelink-cli can't.
Nothing here leaves this PC.
"""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import unittest
import zipfile

from aux_smoke import BUS_SIM, LINK, wiring
from bench import Device, Vdev, wait_until
from bench.cases import run_cases
from ota_fixture import SIM_I2C_BOARD, SIM_SPI_BOARD, aux_image, ota_fixture
from update_integration import Server, channel_index, ed25519, package_record, sha

ROOT = Path(__file__).resolve().parents[2]
NOW = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
NEXT = NOW.rsplit('.', 1)[0] + '.' + str(int(NOW.rsplit('.', 1)[1]) + 1)
TIME = '2027-01-01T12:00:00Z'
NAME = 'KeepMe'
WATCHDOG_MS = 1000  # its maximum


class Site:
    """The website of a test: packages, and the index of the channel release."""

    def __init__(self, folder):
        self.folder, self.server, self.sequence = Path(folder), Server(), 0
        self.keys = self.folder / 'keys.json'
        self.keys.write_text(json.dumps(channel_index.vector_keys()), encoding='utf-8')
        self.env = {**os.environ, 'DRIVELINK_TEST_INDEX': self.server.base + '/file', 'DRIVELINK_TEST_PLAIN_HTTP': '1',
                    'DRIVELINK_TEST_KEYS': str(self.keys), 'DRIVELINK_TEST_FOLDER': str(self.folder / 'user')}

    def package(self, version, name, content, record):
        """The index's entry of a package, whose zip is on the server. `record` makes the record from the files."""
        folder = self.folder / version / name
        folder.mkdir(parents=True, exist_ok=True)
        files = []
        for at, (role, data) in enumerate(content.items()):
            (folder / f'{role}.bin').write_bytes(data)
            files.append(package_record.file_entry(folder / f'{role}.bin', role, 0x10000 * (at + 1)))
        made = record(version, files)
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as out:
            out.writestr('package.json', json.dumps(made))
            for role in content:
                out.write(folder / f'{role}.bin', f'{role}.bin')
        data, path = archive.getvalue(), f'/file/{version}/{name}.zip'
        self.server.files[path] = data
        (self.folder / f'{name}-{version}.zip').write_bytes(data)
        return {'record': made, 'downloads': [{'name': f'drivelink-firmware-{version}-{name}.zip', 'size': len(data), 'sha256': sha(data),
                                               'url': 'https://test.invalid' + path.removeprefix('/file')}]}

    def main(self, version, info, size=200_000):
        image = ota_fixture(77, version, size, board_id=info['board_id'], hwcaps_hash=info['hwcaps_hash'])
        return self.package(version, 'esp32s3', {'app': bytes(image)}, lambda full, files: package_record.firmware(
            full, image='esp32s3', role='main', mcu_name='esp32s3', boards=['esp32s3_devkit'], methods=['serial_rom', 'ota'],
            description='A test image', files=files))

    def aux(self, version, size=30_000, bus=None):
        def record(full, files):
            made = package_record.firmware(full, image='sim_spi', role='aux', mcu_name='esp32s3', boards=['esp32s3_aux_devkit_spi'],
                                           methods=['dfu', 'aux_update', 'aux_recover'], description='A test aux', files=files,
                                           bus=bus or {'type': 'spi'})
            made['target']['boards'] = [{'id': SIM_SPI_BOARD, 'name': 'sim_spi', 'title': "vdev's aux"}]
            return made
        return self.package(version, 'sim_spi', {'bootloader': aux_image(2500, '1.0.0', name='sim_boot_spi'),
                                                 'app': aux_image(size, version)}, record)

    def publish(self, versions, sequence=None, secret='release'):
        """`versions`: {version: packages, or (packages, why it is withdrawn)}, newest first."""
        self.sequence = self.sequence + 1 if sequence is None else sequence
        entries = []
        for version, packages in versions.items():
            packages, withdrawn = packages if isinstance(packages, tuple) else (packages, None)
            entries.append({'version': version, 'commit': 40 * '5', 'published': TIME, 'changelog': f'What {version} brings.\n',
                            'packages': packages, **({'withdrawn': {'reason': withdrawn}} if withdrawn else {})})
        text = json.dumps({'schema': '1.0', 'channel': 'release', 'sequence': self.sequence, 'published': TIME, 'versions': entries})
        key = channel_index.SECRETS[secret]
        self.server.files['/file/release.json'] = channel_index.envelope(text, ed25519.public_key(key), ed25519.sign(key, text.encode()))

    def backups(self):
        return sorted((self.folder / 'user/backups').glob('*.yaml'))


class Cli(Device):
    """A command's last envelope, and its progress in `progress`."""

    def last(self, *command, code=0):
        result = self._run(command, 120)
        lines = [json.loads(line) for line in result.stdout.splitlines()]
        codes = code if isinstance(code, tuple) else (code,)
        assert result.returncode in codes, (command, result.returncode, lines[-1:], result.stderr[-2000:])
        self.progress = [line['data']['progress'] for line in lines[:-1]]
        assert lines[-1]['ok'] == (code == 0), lines[-1]
        if code:
            assert lines[-1]['code'] and lines[-1]['next'] and lines[-1]['exit_code'] == result.returncode, lines[-1]
        return lines[-1]['data'] if code == 0 else lines[-1]


@contextlib.contextmanager
def setting(args, folder, *flags):
    """A vdev, its site and a CLI for both."""
    site = Site(folder)
    try:
        with Vdev(args.vdev, *flags, state=Path(folder) / 'vdev') as vdev:
            yield vdev, site, Cli(args.test_cli, vdev.endpoint, env=site.env)
    finally:
        site.server.stop()


def add_aux(cli):
    bus = cli('add', BUS_SIM, 'bus', 0)['instance']
    aux = cli('add', LINK, 'arm', 0)['instance']
    cli('set', f'{LINK}:{aux}:1={wiring(BUS_SIM, bus)}', f'{LINK}:{aux}:2=0', f'{LINK}:{aux}:3=1', f'{LINK}:{aux}:4=500')
    cli('name', NAME)
    cli('save')
    cli.reboot()
    wait_until(lambda: cli.last('firmware', 'find')['device']['auxes'][0]['answers'], 'the aux to answer')


def kinds(plan):
    return [step.get('method', step['kind']) for step in plan['steps']]


CHANNEL = ('--channel', 'release')
FAULT = 2  # arm_state


def untouched(cli, before):
    """Nothing was installed, and the device stays usable."""
    status = cli('ota-status')
    assert cli('info') == before and status['state'] == 0 and not status['pending_confirm'], status


def whole_set(args, folder):
    """A main and its aux from the index: found, downloaded, checked, backed up, installed and restored."""
    with setting(args, folder) as (_, site, cli):
        before = cli('info')
        add_aux(cli)
        before = cli('info')
        site.publish({NEXT: [site.main(NEXT, before), site.aux(NEXT)], NOW: [site.main(NOW, before)]})

        listed = cli.last('versions', *CHANNEL)
        assert [(entry['version'], entry['verdict']) for entry in listed['versions']] == [(NEXT, 'fits'), (NOW, 'fits')], listed
        assert listed['versions'][0]['changelog'].startswith('What ') and 'offline' not in listed, listed
        device = cli.last('firmware', 'find')['device']
        assert device['auxes'] == [{'node': f'{LINK}:0', 'label': 'arm', 'answers': True, 'firmware_version': NOW,
                                    'board_id': SIM_SPI_BOARD, 'in_bootloader': False}], device
        assert not any(group['configured'] for group in cli('groups')['groups']), 'the borrowed group is given back'

        plan = cli.last('firmware', 'check', *CHANNEL)['plan']
        assert (plan['version'], plan['verdict'], kinds(plan)) == (NEXT, 'fits', ['download', 'backup', 'ota', 'aux_update']), plan
        # Without --yes it is the same plan, and nothing else.
        asked = cli.last('firmware', 'install', *CHANNEL, code=2)
        assert asked['code'] == 'needs_yes' and asked['data']['plan'] == plan, asked
        untouched(cli, before)
        assert not site.backups()

        cli.last('firmware', 'download', *CHANNEL)
        assert [progress['phase'] for progress in cli.progress][-1] == 'download', cli.progress
        zips = [path for path, _ in site.server.seen if path.endswith('.zip')]
        assert len(zips) == 2, zips
        done = cli.last('firmware', 'install', *CHANNEL, '--yes')
        assert [path for path, _ in site.server.seen if path.endswith('.zip')] == zips, 'they come from the cache'
        assert [step['step'] for step in done['done']] == [1, 2, 3], done
        assert {progress['method'] for progress in cli.progress if 'method' in progress} == {'ota', 'aux_update'}, cli.progress
        device = cli.last('firmware', 'find')['device']
        assert device['firmware_version'].startswith(NEXT) and device['auxes'][0]['firmware_version'] == NEXT, device

        # The backup brings the configuration back.
        backup, = site.backups()
        assert done['backup'] == str(backup) and NOW in backup.name and NAME in backup.name, done
        text = backup.read_text(encoding='utf-8')
        assert 'arm' in text and before['device_id'] in text, text
        cli('name', 'Other')
        cli('save')
        cli('config', 'apply', backup)
        assert cli('info')['name'] == NAME

        # Readable output.
        shown = cli._run(('versions', *CHANNEL), 30)
        assert shown.returncode == 0
        plain = subprocess.run([args.test_cli, '--endpoint', cli.endpoint, 'firmware', 'install', *CHANNEL, '--reinstall'],
                               env=site.env, capture_output=True, text=True, encoding='utf-8', timeout=60)
        assert plain.returncode == 2 and '1. Download' in plain.stdout and 'Erases: ' in plain.stdout, plain
        assert 'next: Add --yes' in plain.stderr, plain
    return 'a main and its aux, as one set'


def refusals(args, folder):
    """What ends before anything on the device changes."""
    with setting(args, folder) as (_, site, cli):
        before = cli('info')
        install = ('firmware', 'install', *CHANNEL, '--yes')

        def refused(code, exit_code, *more, command=install):
            failed = cli.last(*command, *more, code=exit_code)
            assert failed['code'] == code, failed
            untouched(cli, before)
            return failed
        refused('no_version', 5)  # the channel has no list yet
        site.publish({NEXT: [site.aux(NEXT)]})
        refused('no_version', 5)
        # The device is newer than the list: nothing goes back unasked.
        site.publish({'0.0.1': [site.main('0.0.1', before)]})
        newer = cli.last(*install)['plan']
        assert newer['up_to_date'] and not newer['steps'] and 'newer than' in newer['notes'][0], newer
        untouched(cli, before)
        assert kinds(cli.last('firmware', 'check', *CHANNEL, '--version', '0.0.1')['plan']) == ['download', 'backup', 'ota']
        site.publish({'9.0.0': ([site.main('9.0.0', before)], 'Motors start at full speed.'), NEXT: [site.main(NEXT, before)]})
        assert cli.last('firmware', 'check', *CHANNEL)['plan']['version'] == NEXT
        assert 'full speed' in refused('refused', 5, '--version', '9.0.0')['error']
        refused('no_version', 5, '--version', '8.0.0')
        for arguments in (('--channel', 'dev'), ('--what',), ('--version',), ('--version', NEXT, '--version', NEXT), ('--aux', 'arm'),
                          (*CHANNEL, '--aux', f'nobody={site.folder}'), ('--backup', 'x', '--no-backup')):
            failed = cli.last('firmware', 'install', *arguments, code=2)
            assert failed['code'] == 'usage', (arguments, failed)

        failed = subprocess.run([args.test_cli, '--endpoint', cli.endpoint, '--json', '--device', 'x', '--token', 'y', '--lease', 'firmware', 'find'],
                                env=site.env, capture_output=True, text=True, timeout=30)
        assert json.loads(failed.stdout)['code'] == 'usage' and failed.returncode == 2, failed

        # A backup that can't be written stops it.
        blocked = site.folder / 'a file'
        blocked.write_text('here first', encoding='utf-8')
        for path in (blocked, blocked / 'backup.yaml'):
            assert 'without a backup' in refused('backup', 1, '--backup', path)['next']
        assert blocked.read_text(encoding='utf-8') == 'here first' and not site.backups()

        # A file of the user, which the list needn't know.
        package = site.folder / f'esp32s3-{NEXT}.zip'
        cli('cmd-config', 0, 0)
        cli('set', f'0:0:4={WATCHDOG_MS}')

        def armed():
            # Without --trust-file: when the command watchdog was faster, the answer is needs_trust, and nothing is installed.
            cli('arm')
            failed = cli.last('firmware', 'install', '--file', package, '--yes', code=(2, 5))
            cli('disarm')
            return failed['code'] == 'armed'
        wait_until(armed, 'the refusal for an armed device', timeout=20)
        cli('set', '0:0:4=200')
        cli('cmd-clear', 0)
        failed = cli.last('firmware', 'install', '--file', package, '--yes', code=2)
        assert failed['code'] == 'needs_trust' and '--trust-file' in failed['next'], failed
        untouched(cli, before)
        damaged = site.folder / 'damaged.zip'
        damaged.write_bytes(package.read_bytes()[:-30])
        refused('package', 6, command=('firmware', 'install', '--file', damaged, '--trust-file', '--yes'))

        # A list that isn't right is never used, and the last good one goes on without a network.
        good = site.server.files['/file/release.json']
        site.publish({NEXT: [site.main(NEXT, before)]}, secret='main')
        refused('unknown_key', 6)
        site.publish({NEXT: [site.main(NEXT, before)]}, sequence=1)
        refused('sequence', 6)
        site.server.files['/file/release.json'] = b'<html>sign in to this network</html>'
        refused('envelope', 6)
        site.server.files['/file/release.json'] = good
        cli.last('firmware', 'download', *CHANNEL, '--version', NEXT)
        site.server.stop()
        offline = cli.last('firmware', 'install', *CHANNEL, '--yes', '--no-backup')
        assert offline['offline'] and 'backup' not in offline and not site.backups(), offline
    return 'refusals leave the device as it was; an install from the cache without a network'


def sets_that_block_arm(args, folder):
    """An aux without firmware in the version, one that refuses its firmware, and one without a bootloader."""
    with setting(args, folder) as (_, site, cli):
        add_aux(cli)
        before = cli('info')
        site.publish({NEXT: [site.main(NEXT, before)]})
        install = ('firmware', 'install', *CHANNEL, '--yes')
        failed = cli.last(*install, code=5)
        assert failed['code'] == 'needs_first' and '--aux arm=FILE' in failed['next'] and '--main-only' in failed['next'], failed
        untouched(cli, before)
        plan = cli.last('firmware', 'check', *CHANNEL, '--main-only')['plan']
        assert plan['verdict'] == 'fits_with_note' and kinds(plan) == ['download', 'backup', 'ota'], plan

        # A file for the aux: one of another board is refused before anything starts, the right one completes the set.
        site.aux(NEXT)
        other = site.folder / 'other_board.bin'
        other.write_bytes(aux_image(3000, NEXT, board=SIM_I2C_BOARD, name='sim_i2c'))
        assert cli.last(*install, '--trust-file', '--aux', f'arm={other}', code=6)['code'] == 'image'
        untouched(cli, before)
        good = site.folder / f'sim_spi-{NEXT}.zip'
        done = cli.last(*install, '--trust-file', '--aux', f'arm={good}')
        assert len(done['done']) == 3 and done['plan']['items'][1]['from_file'], done

        # The recovery writes the bootloader again, and then the app of the main's version.
        site.publish({NEXT: [site.main(NEXT, before), site.aux(NEXT)]})
        plan = cli.last('firmware', 'recover', 'arm', *CHANNEL, code=2)['data']['plan']
        assert kinds(plan) == ['download', 'backup', 'aux_recover', 'aux_update'], plan
        done = cli.last('firmware', 'recover', 'arm', *CHANNEL, '--yes')
        assert 'bootloader back' in done['done'][1]['verified'], done
        assert cli.last('firmware', 'find')['device']['auxes'][0]['firmware_version'] == NEXT
        assert cli.last('firmware', 'recover', 'nobody', *CHANNEL, code=2)['code'] == 'usage'
        # recover has neither --aux nor --main-only, so it doesn't name them.
        site.publish({NEXT: [site.main(NEXT, before), site.aux(NEXT)], NOW: [site.aux(NOW)]})
        failed = cli.last('firmware', 'recover', 'arm', *CHANNEL, '--version', NOW, code=5)
        assert failed['code'] == 'needs_first' and '--version' in failed['next'] and '--aux' not in failed['next'], failed
    return 'a set that blocks ARM, a file for an aux, and a recovery'


def older_device(args, folder):
    """A device of an older core version: no backup, and the plan says what can't be known."""
    with setting(args, folder) as (vdev, site, cli):
        site.publish({NEXT: [site.main(NEXT, cli('info'))]})
        vdev.restart('--core-version', 12)
        cli = Cli(args.test_cli, vdev.endpoint, env=site.env)
        plan = cli.last('firmware', 'check', *CHANNEL)['plan']
        assert kinds(plan) == ['download', 'ota'] and any('BNO055' in note for note in plan['notes']), plan
        failed = cli.last('firmware', 'install', *CHANNEL, '--yes', '--backup', site.folder / 'x.yaml', code=2)
        assert failed['code'] == 'usage' and "can't be read" in failed['error'], failed
        done = cli.last('firmware', 'install', *CHANNEL, '--yes')
        assert 'confirmed' in done['done'][0]['verified'] and 'backup' not in done, done
        assert 'update_only' not in cli('info')
    return 'an older device'


def lost_configuration(args, folder):
    """Firmware that can't read the configuration stays unconfirmed, and the backup is named."""
    with setting(args, folder, '--update-loses-config') as (_, site, cli):
        cli('name', NAME)
        cli('save')
        site.publish({NEXT: [site.main(NEXT, cli('info'))]})
        failed = cli.last('firmware', 'install', *CHANNEL, '--yes', code=6)
        backup, = site.backups()
        assert failed['code'] == 'held_back' and 'ota-confirm' in failed['next'] and str(backup) in failed['next'], failed
        assert failed['data']['backup'] == str(backup) and failed['step'] == 2, failed
        assert cli('ota-status')['pending_confirm'] and cli('info')['name'] == ''
        cli('reboot')
        wait_until(lambda: cli('info')['name'] == NAME, 'the old firmware')
    return 'a lost configuration holds back the confirm and names the backup'


def connection_lost(args, folder):
    """The device goes after its main is installed, while the aux is written: the result tells both."""
    with setting(args, folder) as (vdev, site, cli):
        add_aux(cli)
        site.publish({NEXT: [site.main(NEXT, cli('info')), site.aux(NEXT, size=180_000)]})
        cli.last('firmware', 'download', *CHANNEL)
        process = subprocess.Popen(cli.argv('firmware', 'install', *CHANNEL, '--yes'), env=site.env, text=True, encoding='utf-8',
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        for line in process.stdout:
            progress = json.loads(line).get('data', {}).get('progress', {})
            if progress.get('method') == 'aux_update' and progress['done']:
                vdev.stop()
                break
        out, errors = process.communicate(timeout=90)
        last = json.loads(out.splitlines()[-1])
        assert process.returncode in (3, 4) and last['code'] in ('connection', 'timeout'), (process.returncode, last, errors)
        assert last['step'] == 3 and last['next'], last
        backup, = site.backups()
        assert [step['step'] for step in last['data']['done']] == [1, 2] and last['data']['backup'] == str(backup), last
    return 'a connection lost between two installs'


def auxes_out_of_reach(args, folder):
    """What would fail only after the main was installed is found before it."""
    with setting(args, folder) as (_, site, cli):
        add_aux(cli)
        before = cli('info')
        install = ('firmware', 'install', *CHANNEL, '--yes')
        site.publish({NEXT: [site.main(NEXT, before), site.aux(NEXT)]})
        # Firmware for another bus.
        site.aux(NEXT + '0', bus={'type': 'i2c', 'clock_hz': 400_000})
        wrong = site.folder / f'sim_spi-{NEXT}0.zip'
        failed = cli.last(*install, '--trust-file', '--aux', f'arm={wrong}', code=5)
        assert failed['code'] == 'refused' and 'I2C with 400 kHz' in failed['error'], failed
        untouched(cli, before)

        # The aux answered once and is gone now. The main keeps what its HELLO said.
        cli('set', f'{BUS_SIM}:0:2=0')
        wait_until(lambda: not cli.last('firmware', 'find')['device']['auxes'][0]['answers'], 'the aux to be gone')
        for more in ((), ('--trust-file', '--aux', f'arm={site.folder / f"sim_spi-{NEXT}.zip"}')):
            failed = cli.last(*install, *more, code=5)
            assert failed['code'] == 'needs_first' and "doesn't answer" in failed['error'] and 'recover arm' in failed['next'], failed
            untouched(cli, before)
        cli('set', f'{BUS_SIM}:0:2=65535')
        wait_until(lambda: cli.last('firmware', 'find')['device']['auxes'][0]['answers'], 'the aux to be back')
        assert len(cli.last(*install)['done']) == 3

        # Every subscription group is in use.
        groups = [group['id'] for group in cli('groups')['groups'] if group['kind'] == 'subscription']
        for group in groups:
            cli('sub-config', group, 0, 10, f'{LINK}:0:{0x100}')
        failed = cli.last('firmware', 'find', code=5)
        assert failed['code'] == 'no_group' and 'sub-clear' in failed['next'], failed
    return 'auxes that would fail only after the main'


def last_look(args, folder):
    """The library looks at the device again right before it writes, whatever its caller checked."""
    with setting(args, folder) as (_, _, cli):
        def look():
            result = subprocess.run([args.probe, 'last-check', cli.endpoint], capture_output=True, text=True, timeout=30)
            assert result.returncode == 0, result
            return json.loads(result.stdout)
        assert look() == {'other': 'other_device', 'same': 'ran'}
        cli('cmd-config', 0, 0)
        cli('set', f'0:0:4={WATCHDOG_MS}')

        def armed():
            cli('arm')
            seen = look()
            cli('disarm')
            return seen['same'] == 'armed'  # 'ran' when the command watchdog was faster
        wait_until(armed, 'the refusal for an armed device', timeout=20)
    return 'the last look before writing'


def latched_fault(args, folder):
    """A fault doesn't keep new firmware away, for the plan, the last look and the device (distribution/D-DU9c-1)."""
    control = Path(folder) / 'scenario'
    with setting(args, folder, '--scenario-file', control) as (vdev, site, cli):
        before = cli('info')
        site.main(NEXT, before)
        cli('cmd-config', 0, 0)
        cli('set', f'0:0:4={WATCHDOG_MS}')
        cli('arm')
        vdev.scenario(control, 1, 'fault')
        wait_until(lambda: cli('status')['arm_state'] == FAULT, 'the fault')
        found = cli.last('firmware', 'find')['device']
        assert found['fault'] and not found['armed'], found
        done = cli.last('firmware', 'install', '--file', site.folder / f'esp32s3-{NEXT}.zip', '--trust-file', '--yes')
        assert any('fault is latched' in note for note in done['plan']['notes']), done['plan']
        assert cli('info')['firmware_version'].startswith(NEXT)
    return 'an install while a fault is latched'


def old_list(args, folder):
    """A build that left the list while it was read: the list is read again, once."""
    with setting(args, folder) as (_, site, cli):
        info = cli('info')
        site.publish({NEXT: [site.main(NEXT, info)]})
        old = site.server.files['/file/release.json']
        newer = NEXT + '0'
        site.publish({newer: [site.main(newer, info)]})
        site.server.first['/file/release.json'] = [old]
        del site.server.files[f'/file/{NEXT}/esp32s3.zip']
        assert cli.last('firmware', 'install', *CHANNEL, '--yes')['plan']['version'] == newer
        # Without a device, and gone for good.
        newest = newer + '0'
        site.publish({newest: [site.main(newest, info)]})
        download = [args.test_cli, '--json', 'firmware', 'download', *CHANNEL, '--image', 'esp32s3']
        assert subprocess.run(download, env=site.env, capture_output=True, timeout=60).returncode == 0
        shutil.rmtree(site.folder / 'user/cache')
        del site.server.files[f'/file/{newest}/esp32s3.zip']
        gone = subprocess.run(download, env=site.env, capture_output=True, timeout=60)
        last = json.loads(gone.stdout.splitlines()[-1])
        assert gone.returncode == 3 and last['code'] == 'server', last
    return 'a list that got old'


def cancelling(args, folder):
    """Ctrl+C while the image is written: the old firmware stays. Windows has no Ctrl+C for one process alone."""
    if sys.platform == 'win32':
        raise unittest.SkipTest('needs POSIX signals')
    with setting(args, folder) as (_, site, cli):
        before = cli('info')
        site.publish({NEXT: [site.main(NEXT, before, size=1_500_000)]})
        process = subprocess.Popen(cli.argv('firmware', 'install', *CHANNEL, '--yes'), env=site.env, text=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        for line in process.stdout:
            if json.loads(line).get('data', {}).get('progress', {}).get('phase') == 'write':
                process.send_signal(signal.SIGINT)
                break
        out, _ = process.communicate(timeout=60)
        last = json.loads(out.splitlines()[-1])
        assert process.returncode == 6 and last['code'] == 'cancelled' and last['next'], last
        assert cli('info') == before and not cli('ota-status')['pending_confirm']
    return 'cancelling'


def shipped_program(args, _):
    """drivelink-cli has no way to take another index, key or plain HTTP: it doesn't even know the names."""
    names = (b'DRIVELINK_TEST_INDEX', b'DRIVELINK_TEST_KEYS', b'DRIVELINK_TEST_PLAIN_HTTP', b'DRIVELINK_TEST_FOLDER')
    shipped, test = Path(args.cli).read_bytes(), Path(args.test_cli).read_bytes()
    assert all(name in test for name in names)
    assert not any(name in shipped for name in names)
    return 'the shipped program knows nothing of the test index'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cli', required=True)
    parser.add_argument('--test-cli', required=True)
    parser.add_argument('--vdev', required=True)
    parser.add_argument('--probe', required=True)
    args = parser.parse_args()
    cases = (whole_set, refusals, sets_that_block_arm, older_device, lost_configuration, connection_lost, auxes_out_of_reach, last_look,
             latched_fault, old_list, cancelling, shipped_program)
    return run_cases(cases, args, 'firmware-cli-')


if __name__ == '__main__':
    sys.exit(main())
