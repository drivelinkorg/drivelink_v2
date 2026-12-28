"""F9 shared OTA campaign: vdev or bare board, no motor/IMU needed.

Hardware requires the reviewed F9 partition table/baseline already installed
over UART, plus its application .bin and a distinguishable IDF-built candidate.
Synthetic images in simulated() are for vdev only and must NEVER be flashed.
The final step restores the baseline via OTA and confirms it, in the slot where
it started. After a failure the script brings the board back to that state
(`bench/ota_return.py`) and prints recovery commands only if it can't.
"""
import argparse
import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import time

from bench import Device, is_vdev
from bench.ota_return import bring_back, is_home
from ota_fixture import ota_fixture

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION
# vdev reports the root VERSION with the -vdev marker (host/vdev/CMakeLists.txt).
VDEV_VERSION = (Path(__file__).resolve().parents[2] / 'VERSION').read_text(encoding='utf-8').strip() + '-vdev'


OTA_WRITE_TIMEOUT = 360
OTA_CHUNK_BYTES = 512
APP_MAGIC = b'DLAPP\0\r\n'
APP_DESCRIPTOR_SCAN = 4096
APP_DESCRIPTOR_SIZE = 104
APP_FORMAT = 2
MCU_ESP32S3 = 1
MCU_STM32H723 = 3


class OtaDevice(Device):
    def reboot(self, save=False, *, probe='ota-status', timeout=45):
        # The OTA campaign and proxy checks need the running image identity
        # after reboot. A second REBOOT would roll back an unconfirmed image.
        # H723 loader installs and rollbacks copy flash through QSPI NOR, so
        # allow longer than the default 20 s connect window.
        if save:
            self('save')
        self('reboot')
        return self.connect(timeout=timeout, probe=probe)


def descriptor_offset(data):
    """Locate and validate the embedded format-2 DLAPP descriptor in an S3 or H723 app image."""
    if len(data) >= 376 and data[0] == 0xe9:
        assert struct.unpack_from('<H', data, 12)[0] == 9
        assert struct.unpack_from('<I', data, 32)[0] == 0xabcd5432
        assert data[288:298] == APP_MAGIC + bytes((APP_FORMAT, MCU_ESP32S3))
        assert data[344:376] == data[176:208]
        return 288
    prefix = data[:APP_DESCRIPTOR_SCAN]
    offset = prefix.find(APP_MAGIC)
    assert offset >= 0 and prefix.find(APP_MAGIC, offset + 1) < 0 and offset + APP_DESCRIPTOR_SIZE <= len(prefix), \
        'expected one format-2 DriveLink app descriptor in the first 4 KB'
    desc = data[offset:offset + APP_DESCRIPTOR_SIZE]
    assert desc[8] == APP_FORMAT and desc[9] == MCU_STM32H723 and any(desc[10:12]), \
        'expected an STM32H723 format-2 DriveLink app descriptor'
    assert any(desc[56:88]), 'app descriptor is missing a stamped ELF SHA-256'
    return offset


def identity(image):
    data = Path(image).read_bytes()
    offset = descriptor_offset(data)
    return data, data[offset + 56:offset + 88].hex()


def wrong_board_prefix(data):
    """Return a minimal chunk-aligned prefix whose descriptor carries a mismatched board_id."""
    offset = descriptor_offset(data)
    size = max(OTA_CHUNK_BYTES,
               ((offset + APP_DESCRIPTOR_SIZE + OTA_CHUNK_BYTES - 1) // OTA_CHUNK_BYTES) * OTA_CHUNK_BYTES)
    assert size <= len(data)
    wrong_board = bytearray(data[:size])
    wrong_board[offset + 10] ^= 0x80
    return bytes(wrong_board)


def run(cli_path, endpoint, baseline, candidate, stack_wait=0):
    cli = OtaDevice(cli_path, endpoint)
    original = cli('instances')
    assert all(x['type'] == 5 for x in original), 'requires a loops-only bare-board layout'
    info = cli('info')
    assert info['protocol_version'] == CORE_PROTOCOL_VERSION and not (info['flags'] & 9), info
    refs = [f"5:{loop['id']}:1" for loop in info['loops']] + ['0:0:3', '0:0:4']
    settings = cli('get', *refs)['values']
    a, hash_a = identity(baseline)
    b, hash_b = identity(candidate)
    assert hash_a != hash_b, 'baseline and candidate must have different ELF build hashes'
    start = cli('ota-status')
    assert start['state'] == 0 and not start['pending_confirm'] and start['elf_sha256'] == hash_a, start
    assert cli('arm', code=5)['detail'] == 41, 'requires no command group or active fault'
    try:
        # Explicit retry and rejection contracts on the actual production ops.
        digest = hashlib.sha256(b).hexdigest()
        assert cli('ota-begin', len(b), digest)['offset'] == 0
        assert cli('arm', code=5)['detail'] == 47
        assert cli('ota-write', 0, b[:512].hex(), timeout=OTA_WRITE_TIMEOUT)['offset'] == 512
        assert cli('ota-write', 0, b[:512].hex(), timeout=OTA_WRITE_TIMEOUT)['offset'] == 512
        changed = bytes((b[0] ^ 1,)) + b[1:512]
        assert cli('ota-write', 0, changed.hex(), code=5, timeout=OTA_WRITE_TIMEOUT)['detail'] == 49
        assert cli('ota-write', 600, b[:32].hex(), code=5, timeout=OTA_WRITE_TIMEOUT)['detail'] == 49
        assert cli('ota-finish', code=5)['detail'] == 46
        cli('ota-abort')
        # A reset during a partial upload must keep the confirmed app.
        cli('ota-begin', len(b), digest); cli('ota-write', 0, b[:512].hex(), timeout=OTA_WRITE_TIMEOUT)
        partial = cli.reboot()
        assert partial['elf_sha256'] == hash_a and not partial['pending_confirm'] and partial['state'] == 0, partial
        wrong_board = wrong_board_prefix(b)
        cli('ota-begin', len(wrong_board), hashlib.sha256(wrong_board).hexdigest())
        for pos in range(0, len(wrong_board), OTA_CHUNK_BYTES):
            cli('ota-write', pos, wrong_board[pos:pos + OTA_CHUNK_BYTES].hex(), timeout=OTA_WRITE_TIMEOUT)
        assert cli('ota-finish', code=5)['detail'] == 51
        rejected = cli('ota-status')
        assert rejected['boot_slot'] == rejected['running_slot'] and rejected['elf_sha256'] == hash_a, rejected
        cli('ota-abort')
        cli('ota-begin', 512, '00' * 32); cli('ota-write', 0, b[:512].hex(), timeout=OTA_WRITE_TIMEOUT)
        assert cli('ota-finish', code=5)['detail'] == 50
        cli('ota-abort')
        assert cli('ota-status')['boot_slot'] == start['running_slot']

        ready = cli('ota-upload', candidate, '--upload-only', timeout=OTA_WRITE_TIMEOUT)
        assert ready['state'] == 2 and ready['boot_slot'] == start['running_slot'], ready
        if stack_wait:
            # Hold Ready before a reboot discards task high-water marks.
            time.sleep(stack_wait)
        assert cli('arm', code=5)['detail'] == 47
        cli('ota-abort')
        aborted = cli.reboot()
        assert aborted['elf_sha256'] == hash_a and not aborted['pending_confirm'], aborted

        confirmed = cli('ota-upload', candidate, timeout=OTA_WRITE_TIMEOUT)
        assert confirmed['confirmed'] and confirmed['elf_sha256'] == hash_b, confirmed
        if is_vdev(info):
            assert is_vdev(cli('info')), 'OTA must preserve simulator identity for hardware preflights'
        assert cli.reboot()['elf_sha256'] == hash_b
        pending = cli('ota-upload', baseline, '--no-confirm', '--window', 1, timeout=OTA_WRITE_TIMEOUT)
        assert pending['pending_confirm'] and pending['elf_sha256'] == hash_a, pending
        assert cli('arm', code=5)['detail'] == 48
        assert cli('ota-abort', code=5)['detail'] == 48
        rollback = cli.reboot()
        assert rollback['elf_sha256'] == hash_b and not rollback['pending_confirm'], rollback
        restored = cli('ota-upload', baseline, timeout=OTA_WRITE_TIMEOUT)
        assert restored['confirmed'] and is_home(restored, hash_a, start['running_slot']), restored
        assert cli('instances') == original
        assert cli('get', *refs)['values'] == settings
        assert cli('arm', code=5)['detail'] == 41
        print('PASS OTA duplicate/conflict/gap/hash checks, partial reset, FINISH/ABORT, confirmed boot, rollback, NVS and baseline restoration', flush=True)
    except Exception:
        try:
            # The failure may have come while the board was rebooting.
            print(f'OTA failed; current state: {cli.connect(timeout=45, probe="ota-status")}', flush=True)
            bring_back(cli, baseline, hash_a, hash_b, start['running_slot'])
            print('The board is back on the confirmed baseline in its slot', flush=True)
        except Exception as error:
            print(f'OTA cleanup uncertain: {error}', flush=True)
            print('Recovery: inspect ota-status; ota-abort before reboot, or reboot an unconfirmed candidate to roll back. Restore normal with tools/bench_fw.py normal.', flush=True)
        raise


def ways_back(cli, baseline, candidate):
    """Leave the campaign in each state that a cut-off run can leave, and come back from it."""
    _, hash_a = identity(baseline)
    data, hash_b = identity(candidate)
    slot = cli('ota-status')['running_slot']

    def partial():
        cli('ota-begin', len(data), hashlib.sha256(data).hexdigest())
        cli('ota-write', 0, data[:OTA_CHUNK_BYTES].hex(), timeout=OTA_WRITE_TIMEOUT)

    def upload(image, *options):
        cli('ota-upload', image, *options, timeout=OTA_WRITE_TIMEOUT)

    def pending_baseline():
        upload(candidate)
        upload(baseline, '--no-confirm')

    def replaced_baseline():
        upload(candidate)
        upload(baseline, '--upload-only')

    for leave in (lambda: None, partial, lambda: upload(candidate, '--upload-only'),
                  lambda: upload(candidate, '--no-confirm'), lambda: upload(candidate), pending_baseline,
                  replaced_baseline):
        leave()
        bring_back(cli, baseline, hash_a, hash_b, slot)
        assert is_home(cli('ota-status'), hash_a, slot), cli('ota-status')
    upload(candidate)
    try:
        bring_back(cli, baseline, hash_a, 'ff' * 32, slot)
    except RuntimeError as refused:
        assert 'did not leave this image or slot' in str(refused), refused
    else:
        raise AssertionError('an image that is not of the campaign was accepted')
    assert cli('ota-status')['elf_sha256'] == hash_b, 'a refusal must change nothing'
    bring_back(cli, baseline, hash_a, hash_b, slot)


def simulated(cli_path, endpoint):
    """Same campaign with structurally valid non-executable native fixtures."""
    info = OtaDevice(cli_path, endpoint)('info')
    assert info['firmware_version'] == VDEV_VERSION, 'synthetic images require a fresh vdev baseline'
    with tempfile.TemporaryDirectory(prefix='ota-fixtures-') as folder:
        # Exercise the real CLI file-open boundary outside Windows ANSI paths.
        unicode_dir = Path(folder) / '\u00e9-\U0001f697'
        unicode_dir.mkdir()
        baseline, candidate = Path(folder) / 'native-a.bin', unicode_dir / 'firmw\u00e9.bin'
        for path, seed in ((baseline, 11), (candidate, 77)):
            path.write_bytes(ota_fixture(seed, 'native-candidate', 4096,
                                         board_id=info['board_id'], hwcaps_hash=info['hwcaps_hash']))
        OtaDevice(cli_path, endpoint)('ota-upload', baseline, timeout=OTA_WRITE_TIMEOUT)
        run(cli_path, endpoint, baseline, candidate)
        ways_back(OtaDevice(cli_path, endpoint), baseline, candidate)
        # Another image's file still uploads, with a warning naming both images.
        other = Path(folder) / 'native-r2.bin'
        other.write_bytes(ota_fixture(12, 'native-candidate', 4096, board_id=info['board_id'],
                                      hwcaps_hash=info['hwcaps_hash'], image='esp32s3-r2-xip'))
        warned = OtaDevice(cli_path, endpoint)('ota-upload', other, '--upload-only', timeout=OTA_WRITE_TIMEOUT)
        assert warned['state'] == 2 and 'esp32s3-r2-xip' in warned['image_warning'], warned
        assert info['image'] in warned['image_warning'], warned
        OtaDevice(cli_path, endpoint)('ota-abort')
        if endpoint.startswith('tcp://'):
            from ota_cli_failure import check, pipeline_reboot
            cli = OtaDevice(cli_path, endpoint)
            check(cli_path, endpoint, candidate, boot_reconnect=True)
            cli('ota-upload', baseline, timeout=OTA_WRITE_TIMEOUT)
            check(cli_path, endpoint, candidate, hold_commit=True)
            ready = cli('ota-status')
            assert ready['state'] == 2 and ready['boot_slot'] == ready['running_slot'], ready
            cli('ota-abort')
            pipeline_reboot(cli, endpoint, baseline, candidate)
            check(cli_path, endpoint, candidate, mismatch=True)
            assert cli('ota-status')['pending_confirm']
            rolled_back = cli.reboot()
            assert rolled_back['elf_sha256'] == identity(baseline)[1] and not rolled_back['pending_confirm'], rolled_back


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cli', required=True)
    ap.add_argument('--endpoint', required=True)
    ap.add_argument('--baseline', required=True)
    ap.add_argument('--candidate', required=True)
    ap.add_argument('--stack-wait', type=float, default=0, help='hold Ready for stack observation before reboot')
    args = ap.parse_args()
    run(args.cli, args.endpoint, args.baseline, args.candidate, args.stack_wait)
