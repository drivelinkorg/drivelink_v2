"""Updates of older core versions, and updates that lose something, on vdev with the real CLI.

vdev plays the older device (`--core-version`) and the image that can't read the saved configuration
(`--update-loses-config`); host/vdev/README.md says how. The same update of the real v0.3.2 runs in
QEMU (tools/qemu_s3.py, `older`).
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
import tempfile

from bench import Device, Vdev
from bench.ota_return import reboot
from ota_fixture import ota_fixture

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION

OLDER = 12
CONFIG_LOADED = 4                   # a flag of GET_INFO
BUS, IMU, IMU_BUS_REF = 0x41, 48, 8     # bus.i2c, imu.i2c and its param `bus`
BNO055 = 0x28
FAILED = 1                          # the state of an instance
NAME = 'KeepMe'


def fixture(folder, cli):
    """A synthetic image for this vdev, with what the identity check compares. Never flash it."""
    info = cli('info')
    path = Path(folder) / 'candidate.bin'
    path.write_bytes(ota_fixture(77, 'native-candidate', 4096, board_id=info['board_id'], hwcaps_hash=info['hwcaps_hash']))
    return path


def older_device(args, folder):
    """An update, a rollback and everything that is refused, on a device with core v12."""
    with Vdev(args.vdev, state=Path(folder) / 'older') as vdev:
        cli = Device(args.cli, vdev.endpoint)
        image = fixture(folder, cli)
        cli('name', NAME)
        cli('save')
        vdev.restart('--core-version', OLDER)
        cli = Device(args.cli, vdev.endpoint)
        before = cli('info')
        assert before['protocol_version'] == OLDER and before['update_only'] and before['name'] == NAME, before
        assert before['image'] == '' and before['board_id'] == 1, before

        # ARM first of all. Nothing of it reaches the device: the version check refuses it.
        for command in (['arm'], ['save'], ['factory-reset'], ['name', 'x'], ['get', '0:0:3'], ['set', '0:0:3=1'], ['instances'],
                        ['add', 5, 'x'], ['types'], ['status'], ['diag-entries'], ['sub-clear', 0], ['aux-update-status']):
            refused = cli(*command, code=6)
            assert f'incompatible core protocol v{OLDER}; expected v{CORE_PROTOCOL_VERSION}' in refused['error'], (command, refused)
            assert 'only a firmware update is possible' in refused['error'], (command, refused)
        assert 'only a firmware update is possible' in cli('reboot-to-loader', code=2)['error']
        cli('disarm')

        # An upload that stays prepared, and the way out of it.
        ready = cli('ota-upload', image, '--upload-only')
        assert ready['state'] == 2 and 'BNO055' in ready['older_warning'], ready
        cli('ota-abort')
        assert cli('ota-status')['state'] == 0

        # The new image speaks the current version. A reset without the confirm brings the older one back.
        pending = cli('ota-upload', image, '--no-confirm')
        assert pending['pending_confirm'] and pending['rebooted'] and 'held_back' not in pending, pending
        assert cli('info')['protocol_version'] == CORE_PROTOCOL_VERSION
        rolled_back = reboot(cli)
        assert rolled_back['running_slot'] == 0 and not rolled_back['pending_confirm'], rolled_back
        assert cli('info') == before

        confirmed = cli('ota-upload', image)
        assert confirmed['confirmed'] and not confirmed['pending_confirm'], confirmed
        assert reboot(cli)['running_slot'] == 1
        after = cli('info')
        assert after['protocol_version'] == CORE_PROTOCOL_VERSION and after['name'] == NAME and 'update_only' not in after, after
        assert cli('ota-upload', image, '--upload-only').get('older_warning') is None
        cli('ota-abort')
    return 'v12: update, confirm, rollback and refusals'


def lost_configuration(args, folder):
    """An image that can't read the saved layout stays unconfirmed."""
    with Vdev(args.vdev, '--update-loses-config', state=Path(folder) / 'lost') as vdev:
        cli = Device(args.cli, vdev.endpoint)
        image = fixture(folder, cli)

        # Saved, but never loaded by a restart: the flag of GET_INFO is clear before the update and after it.
        cli('name', NAME)
        cli('save')
        assert not cli('info')['flags'] & CONFIG_LOADED
        refused = cli('ota-upload', image, code=6)
        assert 'could not load the saved configuration' in refused['error'] and 'ota-confirm' in refused['error'], refused
        assert cli('ota-status')['pending_confirm'] and cli('info')['name'] == ''
        reboot(cli)
        info = cli('info')
        assert info['name'] == NAME and info['flags'] & CONFIG_LOADED, info

        # Loaded by a restart.
        pending = cli('ota-upload', image, '--no-confirm')
        assert pending['held_back'] == ['config_lost'] and not pending['confirmed'], pending
        reboot(cli)
        assert cli('info')['name'] == NAME
        cli('ota-upload', image, code=6)
        cli('ota-confirm')      # the user's choice
        assert not reboot(cli)['pending_confirm'] and cli('info')['name'] == ''

    with Vdev(args.vdev, '--update-loses-config', state=Path(folder) / 'blank') as vdev:
        cli = Device(args.cli, vdev.endpoint)
        assert cli('ota-upload', image)['confirmed'], 'nothing was saved, so nothing is lost'
    return 'a lost configuration holds back the confirm'


def failed_module(args, folder):
    """A module that ran before the update and fails after it holds back the confirm. One that had failed doesn't."""
    scenario = Path(folder) / 'scenario'
    with Vdev(args.vdev, '--scenario-file', scenario, state=Path(folder) / 'module') as vdev:
        cli = Device(args.cli, vdev.endpoint)
        image = fixture(folder, cli)
        sensor = next(loop['id'] for loop in cli('info')['loops'] if not loop['realtime'])
        bus = cli('add', BUS, 'bus', sensor)['instance']
        imu = cli('add', IMU, 'imu', sensor)['instance']
        cli('set', f'{BUS}:{bus}:1=0', f'{BUS}:{bus}:2=8', f'{BUS}:{bus}:3=9', f'{IMU}:{imu}:{IMU_BUS_REF}={BUS << 8 | bus}')
        cli('save')
        reboot(cli)

        def state():
            return next(i['state'] for i in cli('instances') if i['type'] == IMU)
        assert state() == 0, cli('instances')
        # One more instance, saved without a restart: as many run after the update as before, and still a module is lost.
        cli('add', 5, 'extra')
        cli('save')
        vdev.scenario(scenario, 1, f'i2c-unplug 0 {BNO055}')
        refused = cli('ota-upload', image, code=6)
        assert 'a module that ran before fails' in refused['error'], refused
        assert state() == FAILED and cli('ota-status')['pending_confirm']
        reboot(cli)             # back on the old image, where it fails now too
        assert state() == FAILED and not cli('ota-status')['pending_confirm']
        assert cli('ota-upload', image)['confirmed'], 'it had failed before the update'
    return 'a module that fails holds back the confirm'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cli', required=True)
    parser.add_argument('--vdev', required=True)
    args = parser.parse_args()
    cases = (older_device, lost_configuration, failed_module)
    with tempfile.TemporaryDirectory(prefix='older-core-') as root, ThreadPoolExecutor(len(cases)) as pool:
        running = []
        for case in cases:
            folder = Path(root) / case.__name__
            folder.mkdir()
            running.append(pool.submit(case, args, folder))
        for done in running:
            print('PASS', done.result(), flush=True)


if __name__ == '__main__':
    main()
