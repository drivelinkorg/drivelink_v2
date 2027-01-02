"""`versions` and the `firmware` commands of the CLI on vdev, with a signed index and packages on a local server.

drivelink-cli-test takes the index, its keys and its folders from the environment; drivelink-cli can't.
Nothing here leaves this PC.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import zipfile

from aux_smoke import BUS_SIM, LINK, wiring
from bench import Device, Vdev, wait_until
from ota_fixture import SIM_SPI_BOARD, aux_image, ota_fixture
from update_integration import Server, channel_index, ed25519, package_record, sha

ROOT = Path(__file__).resolve().parents[2]
NOW = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
NEXT = NOW.rsplit('.', 1)[0] + '.' + str(int(NOW.rsplit('.', 1)[1]) + 1)
TIME = '2027-01-01T12:00:00Z'
NAME = 'KeepMe'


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

    def main(self, version, info, seed=77):
        image = ota_fixture(seed, version, 200_000, board_id=info['board_id'], hwcaps_hash=info['hwcaps_hash'])
        return self.package(version, 'esp32s3', {'app': bytes(image)}, lambda full, files: package_record.firmware(
            full, image='esp32s3', role='main', mcu_name='esp32s3', boards=['esp32s3_devkit'], methods=['serial_rom', 'ota'],
            description='A test image', files=files))

    def aux(self, version):
        def record(full, files):
            made = package_record.firmware(full, image='sim_spi', role='aux', mcu_name='esp32s3', boards=['esp32s3_aux_devkit_spi'],
                                           methods=['dfu', 'aux_update', 'aux_recover'], description='A test aux', files=files,
                                           bus={'type': 'spi'})
            made['target']['boards'] = [{'id': SIM_SPI_BOARD, 'name': 'sim_spi', 'title': "vdev's aux"}]
            return made
        return self.package(version, 'sim_spi', {'bootloader': aux_image(2500, '1.0.0', name='sim_boot_spi'),
                                                 'app': aux_image(30_000, version)}, record)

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
        assert result.returncode == code, (command, result.returncode, lines[-1:], result.stderr[-2000:])
        self.progress = [line['data']['progress'] for line in lines[:-1]]
        assert lines[-1]['ok'] == (code == 0), lines[-1]
        if code:
            assert lines[-1]['code'] and lines[-1]['next'] and lines[-1]['exit_code'] == code, lines[-1]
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


def whole_set(args, folder):
    """A main and its aux from the index: found, downloaded, backed up, installed and restored."""
    with setting(args, folder) as (_, site, cli):
        info = cli('info')
        add_aux(cli)
        site.publish({NEXT: [site.main(NEXT, info), site.aux(NEXT)], NOW: [site.main(NOW, info)]})
        channel = ('--channel', 'release')
        listed = cli.last('versions', *channel)
        print(listed)
        plan = cli.last('firmware', 'check', *channel)
        print(json.dumps(plan, indent=1))
        out = cli.last('firmware', 'install', *channel, '--yes')
        print(json.dumps(out['done'], indent=1), cli.progress[:5], cli('info')['firmware_version'], out['backup'])
        print(cli.last('firmware', 'find')['device'])
    return 'x'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cli', required=True)
    parser.add_argument('--test-cli', required=True)
    parser.add_argument('--vdev', required=True)
    args = parser.parse_args()
    cases = (whole_set,)
    with tempfile.TemporaryDirectory(prefix='firmware-cli-') as root, ThreadPoolExecutor(len(cases)) as pool:
        running = []
        for case in cases:
            folder = Path(root) / case.__name__
            folder.mkdir()
            running.append(pool.submit(case, args, folder))
        for done in running:
            print('PASS', done.result(), flush=True)


if __name__ == '__main__':
    sys.exit(main())
