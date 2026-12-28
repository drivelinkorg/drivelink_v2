"""End-to-end aux firmware update on drivelink-vdev (docs/protocol/aux-update.md).

bus.sim's aux runs the F411's update code over RAM flash behind the real
link.aux node. This adds a bus.sim and two link.aux on loop 0, then checks:

- refusals: an image for the other bus, one for another board, another
  version without --allow-version-mismatch, an instance without an aux;
- a full update, after which the aux runs the new image and ARM works;
- another version blocks ARM until a matching image is installed;
- the CLI killed mid-update: the update holds and ARM stays refused; an abort
  leaves the aux in its bootloader, and the same command goes on from there;
- a recovery aborted after a partial write holds the bus's second aux in reset, and leaves an
  aux that doesn't start; `aux-recover` brings it back, with its app updated by
  the same command.

The images are small, to keep the run short. The native tests cover several
sectors.

vdev only. Requires a clean loops-only layout with idle groups and restores
the original saved layout and settings on exit.
"""
import argparse
import hashlib
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlparse

from aux_smoke import BLOCKS_ARM, BUS_SIM, LINK, LINK_DOWN, diag_active, wiring
from bench import Device, Vdev, is_vdev, preflight, preserve_layout, wait_until
from frame_proxy import UartCommProto
from ota_fixture import SIM_I2C_BOARD, SIM_MCU, SIM_SPI_BOARD, aux_image
from protocol import CORE_PROTOCOL_VERSION, encode_frame

LINK_STATE, LINK_FW_VERSION = 256, 262          # link.aux signals
DOWN, CYCLIC, HELD_IN_RESET, UPDATING = 0, 3, 4, 5  # LINK_STATE's values
# Result details.
UNSUPPORTED, AUX_UPDATE_ACTIVE, AUX_UPDATE_IMAGE = 9, 76, 79


def progress(lines):
    """The CLI's progress lines as (state, percent)."""
    for line in lines:
        words = line.split()
        if len(words) == 3 and words[0] == 'aux' and words[2].endswith('%'):
            yield words[1], int(words[2][:-1])


def cut_update(command, percent):
    """Kill the CLI once it has sent `percent` of the image."""
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        reached = any(state == 'receiving' and sent >= percent for state, sent in progress(process.stderr))
    finally:
        process.kill()
        process.communicate()
    assert reached, 'the update ended before the CLI was killed'


def resume_update(command, percent, timeout=60):
    """Run the same command again; it must go on from at least `percent`. Returns its result."""
    result = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
    assert result.returncode == 0, (result.stdout, result.stderr)
    first = next(sent for state, sent in progress(result.stderr.splitlines()) if state == 'receiving')
    assert first >= percent, ('it must go on, not start over', result.stderr)
    data = json.loads(result.stdout)['data']
    assert data['state'] == 'done', data
    return data


def aux_request(endpoint, op, body):
    """Send one core AuxUpdate request to vdev and return its reply body."""
    remote = urlparse(endpoint)
    assert remote.scheme == 'tcp', endpoint
    header = bytes((CORE_PROTOCOL_VERSION, 1, 10, op))
    buffered = bytearray()
    with socket.create_connection((remote.hostname, remote.port), timeout=5) as connection:
        connection.sendall(encode_frame(0x01, header + body))
        deadline = time.monotonic() + 5
        while (remaining := deadline - time.monotonic()) > 0:
            connection.settimeout(remaining)
            chunk = connection.recv(4096)
            if not chunk:
                break
            buffered.extend(chunk)
            while (frame := UartCommProto._scan(buffered)) is not None:
                kind, reply = frame
                if kind == 0x41 and reply[:4] == header:
                    assert reply[4:6] == b'\0\0', ('AuxUpdate request refused', op, reply.hex())
                    return reply[6:]
    raise AssertionError(('no AuxUpdate reply', op))


def run(cli_path, endpoint):
    cli = Device(cli_path, endpoint)
    info, snapshot = preflight(cli)
    assert is_vdev(info), 'aux_update_smoke.py runs on vdev only (bus.sim)'
    version = info['firmware_version'].split('-')[0].split('+')[0]
    snapshot.temporary = [(BUS_SIM, 'update_bus'), (LINK, 'update_aux'), (LINK, 'other_aux')]
    with tempfile.TemporaryDirectory() as directory, preserve_layout(cli, info, snapshot):
        def write(filename, *args, **kwargs):
            path = Path(directory) / filename
            path.write_bytes(aux_image(*args, **kwargs))
            return path

        bus, link, other = (cli('add', type_, label, 0)['instance'] for type_, label in snapshot.temporary)
        for node, (node_id, nrst) in {link: (0, 1), other: (1, 2)}.items():
            cli('set', f'{LINK}:{node}:1={wiring(BUS_SIM, bus)}', f'{LINK}:{node}:2={node_id}',
                f'{LINK}:{node}:3={nrst}', f'{LINK}:{node}:4=500')
        cli.reboot()
        cli('cmd-config', 0, 0)  # ARM needs a command group; an empty one counts
        cli('sub-config', 0, 0, 50, f'{LINK}:{link}:{LINK_FW_VERSION}', f'{LINK}:{link}:{LINK_STATE}',
            f'{LINK}:{other}:{LINK_STATE}')

        def arms():
            cli('arm')
            cli('disarm')
            if cli('status')['arm_state'] == 2:  # the command watchdog came first
                cli('ack-fault')

        def up():
            for node in link, other:
                wait_until(lambda node=node: not diag_active(cli, LINK, LINK_DOWN, node), 'the link to come up')

        def fw_version():
            return cli('sub-stream', 0)['typed_values'][0]

        def states():
            return tuple(cli('sub-stream', 0)['typed_values'][1:])

        up()
        assert cli('aux-update-status')['state'] == 'idle'

        def refused(node, path, code=5, detail=None):
            envelope = cli('aux-update', node, path, code=code)
            assert detail is None or envelope['detail'] == detail, envelope

        refused('update_aux', write('other_bus.bin', 3000, version, board=SIM_I2C_BOARD, name='sim_i2c'),
                detail=AUX_UPDATE_IMAGE)
        refused('update_aux', write('old.bin', 3000, '9.8.7'), code=2)
        refused('nobody', write('good.bin', 3000, version), code=2)
        refused('update_bus', write('good.bin', 3000, version), detail=UNSUPPORTED)
        assert cli('aux-update-status')['state'] == 'idle', 'a refused BEGIN starts nothing'
        refused('update_aux', write('other_board.bin', 3000, version, board=SIM_I2C_BOARD))
        status = cli('aux-update-status')
        assert (status['state'], status['error'], status['error_detail']) == ('error', 'board', SIM_SPI_BOARD), status
        up()
        print('PASS refusals: bus, board, version, node; the aux still runs', flush=True)

        done = cli('aux-update', f'{LINK}:{link}', write('new.bin', 6001, version))
        assert done['state'] == 'done' and done['programmed'] == 6001, done
        up()
        arms()
        print(f'PASS a full update: 6001 bytes in {done["elapsed_ms"]} ms, then ARM', flush=True)

        old = write('old.bin', 3000, '9.8.7')
        assert cli('aux-update', 'update_aux', old, '--allow-version-mismatch')['state'] == 'done'
        wait_until(lambda: fw_version() == 0x090807, 'the other version to report')
        assert cli('arm', code=5)['detail'] == BLOCKS_ARM
        cli('aux-update', 'update_aux', write('good.bin', 3000, version))
        up()
        arms()
        print('PASS another version blocks ARM until a matching image is installed', flush=True)

        # The host goes away mid-update.
        large = write('large.bin', 12_000, version)
        command = cli.argv('aux-update', 'update_aux', large)
        cut_update(command, 20)
        status = cli('aux-update-status')
        assert status['state'] == 'receiving' and status['programmed'] >= 2400, status
        assert cli('arm', code=5)['detail'] == AUX_UPDATE_ACTIVE
        refused('update_aux', write('good.bin', 3000, version), detail=AUX_UPDATE_ACTIVE)
        cli('aux-update-abort')
        wait_until(lambda: cli('aux-update-status')['state'] == 'idle', 'the abort')
        assert cli('arm', code=5)['detail'] == BLOCKS_ARM, 'the aux waits in its bootloader'
        resume_update(command, 20)
        up()
        arms()
        print('PASS the CLI killed mid-update: ARM refused, abort holds the aux, the same command goes on', flush=True)

        # The bootloader goes, and comes back through the ROM bootloader.
        boot_name = 'sim_boot_spi'
        boot = write('boot.bin', 2500, '9.8.7', name=boot_name)  # its version isn't compared
        app = write('good.bin', 3000, version)
        refused('update_aux', boot, code=2)
        cli('aux-recover', 'update_aux', app, code=2)
        # The CLI can queue FINISH while STATUS still says receiving. Drive RECOVER
        # and one WRITE directly so the bootloader cannot finish before the abort.
        boot_bytes = boot.read_bytes()
        begin = struct.pack('<BBI32sBH16s', LINK, link, len(boot_bytes), hashlib.sha256(boot_bytes).digest(),
                            SIM_MCU, SIM_SPI_BOARD, boot_name.encode('ascii'))
        reply = aux_request(endpoint, 6, begin)  # RECOVER
        assert not reply, reply
        wait_until(lambda: cli('aux-update-status')['state'] == 'receiving', 'the bootloader erase', timeout=30)
        partial = boot_bytes[:512]
        reply = aux_request(endpoint, 2, struct.pack('<IH', 0, len(partial)) + partial)  # WRITE
        assert struct.unpack('<IH', reply)[0] == len(partial), reply
        wait_until(lambda: cli('aux-update-status')['programmed'] == len(partial), 'the partial bootloader write')
        status = cli('aux-update-status')
        assert (status['kind'], status['state']) == ('recovery', 'receiving'), status
        assert cli('arm', code=5)['detail'] == AUX_UPDATE_ACTIVE
        wait_until(lambda: states() == (UPDATING, HELD_IN_RESET), 'the other aux to be held')
        cli('aux-update-abort')
        wait_until(lambda: cli('aux-update-status')['state'] == 'idle', 'the recovery abort')
        wait_until(lambda: states() == (DOWN, CYCLIC), 'the target to stay down and the other aux to come back')
        # The app for another board fails after the bootloader is back.
        other_app = write('other_board.bin', 3000, version, board=SIM_I2C_BOARD)
        failed = cli('aux-recover', 'update_aux', boot, other_app, code=5)
        assert 'the bootloader is recovered' in failed['error'], failed
        done = cli('aux-recover', 'update_aux', boot, app)
        assert done['bootloader']['state'] == 'done' and done['bootloader']['programmed'] == 2500, done
        assert done['app']['state'] == 'done' and done['app']['kind'] == 'update', done
        up()
        arms()
        print(f'PASS recovery: the bootloader in {done["bootloader"]["elapsed_ms"]} ms, then the app and ARM', flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cli', required=True)
    ap.add_argument('--vdev', required=True, help='the drivelink-vdev binary, run with its own state')
    args = ap.parse_args()
    with Vdev(args.vdev) as vdev:
        run(args.cli, vdev.endpoint)


if __name__ == '__main__':
    try:
        main()
    except (AssertionError, RuntimeError) as exc:
        sys.exit(f'aux_update_smoke.py: {exc}')
