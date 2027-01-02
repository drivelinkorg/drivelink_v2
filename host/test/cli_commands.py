"""The CLI's commands that no other test runs, and what each command refuses, against vdev."""
import argparse
import json
import os
import subprocess
import tempfile
from pathlib import Path

from bench.cli import Device
from bench.vdev import Vdev
from motor_smoke import MOCK_ACT, MOCK_FB, PID
from ota_fixture import ota_fixture

ROM_LOADER_EXIT = 87  # vdev where a board enters its ROM loader (simulation/D-59)

# (arguments, the error): refused before the command reaches the device.
USAGE = (
    (('no-such-command',), 'unknown command: no-such-command'),
    (('info', 'x'), 'wrong argument count for info'),
    (('save', 'x'), 'wrong argument count for save'),
    (('enums', '5'), 'wrong argument count for enums'),
    (('ota-status', 'x'), 'wrong argument count for ota-status'),
    (('capture-arm', 'x'), 'wrong argument count for capture-arm'),
    (('groups', 'x'), 'wrong argument count for groups'),
    (('testgen-stop',), 'wrong argument count for testgen-stop'),
    (('name', 'a', 'b'), 'name takes zero or one argument'),
    (('instances', 'all'), 'instances [pending]'),
    (('add', '5'), 'add TYPE LABEL [LOOP]'),
    (('get',), 'batch requires 1..64 refs'),
    (('get', *('0:0:4',) * 65), 'batch requires 1..64 refs'),
    (('get', '0:0:4=1'), 'set requires REF=VALUE; get requires REF'),
    (('get-pending', '0:0:4=1'), 'set requires REF=VALUE; get requires REF'),
    (('set', '0:0:4'), 'set requires REF=VALUE; get requires REF'),
    (('get', '5:0:256'), 'get/set accepts parameter items'),
    (('action',), 'action REF [ARG...] [--blob HEX]'),
    (('action', '0:0:4'), 'target must be an action'),
    (('time-ping', '1'), 'time-ping | time-sync [DURATION_S]'),
    (('time-sync', '1', '2'), 'time-ping | time-sync [DURATION_S]'),
    (('time-sync', '0'), 'duration must be positive'),
    (('sub-config', '0', '0'), 'missing group configuration arguments'),
    (('cmd-config', '0'), 'missing group configuration arguments'),
    (('sub-enable', '0', 'on'), 'sub-enable expects true or false'),
    (('sub-stream',), 'sub-stream GROUP [COUNT]'),
    (('sub-stream', '0', '1', '2'), 'sub-stream GROUP [COUNT]'),
    (('sub-stream', '0'), 'group is not configured'),
    (('sub-csv', '0'), 'sub-csv writes CSV; omit --json'),
    (('cmd-send', '0'), 'cmd-send GROUP COUNTER [VALUE...]'),
    (('cmd-send', '0', '1'), 'group is not configured'),
    (('cmd-run', '0', '10'), 'cmd-send GROUP COUNTER [VALUE...]'),
    (('keepalive', '0', '10', '5', '1'), 'cmd-send GROUP COUNTER [VALUE...]'),
    (('testgen-start', '0'), 'testgen expects LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT'),
    (('testgen-run', '0', '10', '100'), 'testgen expects LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT'),
    (('testgen-wait',), 'testgen-wait LOOP [TIMEOUT_MS]'),
    (('testgen-wait', '0'), 'testgen is idle'),
    (('capture-config', '0', '1', '10', '0', 'manual'), 'capture-config LOOP DIVIDER SAMPLES PRE_TRIGGER TRIGGER REF...'),
    (('capture-config', '0', '1', '10', '0', 'threshold', '5:0:256'), 'missing trigger arguments'),
    (('capture-config', '0', '1', '10', '0', 'threshold', '5:0:256', 'up', '1', '5:0:256'), 'edge must be rising or falling'),
    (('capture-config', '0', '1', '10', '0', 'value_change', '5:0:256'), 'missing trigger arguments'),
    (('capture-wait', '1', '2'), 'capture-wait [TIMEOUT_MS]'),
    (('capture-wait',), 'capture is idle'),
    (('capture-read', '--json'), 'capture-read [--csv]'),
    (('status', '1', '2'), 'status/events [COUNT]'),
    (('events', '1', '2'), 'status/events [COUNT]'),
    (('ota-begin', '1', '00'), 'OTA SHA256 must be 32 bytes'),
    (('ota-upload',), 'ota-upload IMAGE [--upload-only | --no-confirm] [--window 1..4]'),
    (('ota-upload', 'x', '--force'), 'unknown/repeated OTA option'),
    (('ota-upload', 'x', '--upload-only', '--no-confirm'), 'invalid OTA options'),
    (('aux-update', 'x'), 'aux-update NODE IMAGE [--allow-version-mismatch]'),
    (('aux-recover', 'x'), 'aux-recover NODE BOOT_IMAGE [APP_IMAGE] [--allow-version-mismatch]'),
    (('disarm', 'x'), 'disarm takes no arguments'),
    (('config',), 'config needs export, schema, validate, diff, apply or plan'),
    (('config', 'load'), 'unknown config command: load'),
    (('config', 'diff'), 'config diff needs a file path'),
    (('config', 'diff', 'a', 'b'), 'config diff takes one file path'),
    (('config', 'diff', 'a', '--no-save'), 'unknown option for config diff: --no-save'),
    (('config', 'export', '--patch'), 'unknown option for config export: --patch'),
    (('config', 'export', '--reset-defaults'), 'unknown option for config export: --reset-defaults'),
    (('config', 'export', '--schema'), 'missing value for --schema'),
    (('config', 'export', '--schema', ''), '--schema needs a nonempty one-line URI'),
    (('config', 'validate', 'a', '--force-device'), 'unknown option for config validate: --force-device'),
    (('config', 'apply', 'a', '--patch', '--patch'), 'duplicate config option: --patch'),
    (('config', 'apply', 'a', '--board', 'x'), 'unknown option for config apply: --board'),
    (('config', 'apply', 'a', '--no-save', '--reboot'), '--no-save and --reboot cannot be combined'),
    (('config', 'apply', 'a', '--wait'), '--wait needs --reboot'),
    (('config', 'apply', 'a', '--wait-timeout-ms', '0'), '--wait-timeout-ms must be positive'),
    (('config', 'apply', 'a', '--wait-timeout-ms', '5'), '--wait-timeout-ms needs --wait'),
    (('config', 'plan', 'a', '--expand'), '--expand needs --patch'),
    (('config', 'plan', 'a', '--aux-board', 'x'), '--aux-board needs LABEL=BOARD'),
    (('config', 'plan', 'a', '--aux-board', 'x=1', '--aux-board', 'x=2'), 'duplicate --aux-board for x'),
    (('config', 'plan', 'a', '--uart-link-pins', '4'), '--uart-link-pins needs TX,RX'),
)

# (global options and the command, the error): refused without a connection.
OPTIONS = (
    ((), '--endpoint and COMMAND required; use --help'),
    (('info',), '--endpoint and COMMAND required; use --help'),
    (('--endpoint',), 'missing value for --endpoint'),
    (('--device', ''), '--device needs an alias or device id'),
    (('--endpoint', 'serial://none', '--lease', 'info'), '--lease needs --device'),
    (('--endpoint', 'serial://none', '--device', 'x', 'info'), '--device needs a tcp:// agent endpoint'),
    (('--endpoint', 'tcp://127.0.0.1:1', '--device', 'x', 'info'), '--device needs --token or DRIVELINK_AGENT_TOKEN'),
    (('--endpoint', 'tcp://127.0.0.1:1', 'agent-clients'), 'agent-clients needs --device'),
    (('--endpoint', 'tcp://127.0.0.1:1', 'agent-devices', 'x'), 'agent-devices takes no arguments'),
    (('--endpoint', 'tcp://127.0.0.1:1', '--device', 'x', 'agent-devices'), 'agent-devices lists devices; omit --device'),
    (('--endpoint', 'serial://none', 'agent-devices'), 'agent-devices needs a tcp:// agent endpoint'),
    (('--endpoint', 'tcp://127.0.0.1:1', 'agent-devices'), 'agent-devices needs --token or DRIVELINK_AGENT_TOKEN'),
    (('agent-browse', 'x'), 'agent-browse [--timeout-ms N] takes no other arguments'),
    (('--endpoint', 'tcp://127.0.0.1:1', 'agent-browse'), 'agent-browse finds agents; omit --endpoint'),
    (('--device', 'x', 'agent-browse'), 'agent-browse finds agents; omit --device'),
    (('--token', 'x', 'agent-browse'), 'agent-browse finds agents; omit --token'),
    (('--lease', 'agent-browse'), '--lease does not apply to agent-browse'),
    (('--endpoint', 'tcp://127.0.0.1:1', '--token', 'x', '--device', 'x', '--lease', 'ota-upload', 'x'),
     '--lease does not apply to ota-upload'),
    (('--endpoint', 'tcp://127.0.0.1:1', '--token', 'x', '--device', 'x', '--lease', 'config', 'diff', 'x'),
     '--lease only applies to config apply'),
    (('app',), 'app check, app update, app rollback or app source'),
    (('app', 'install'), 'app check, app update, app rollback or app source'),
    (('app', 'check', '--yes'), "app check doesn't take --yes"),
    (('app', 'update', '--channel', 'dev'), 'the channel is release or main'),
    (('app', 'source'), 'app source release, or app source main'),
    (('app', 'source', 'dev'), 'the channel is release or main'),
    (('app', 'update', '--channel'), "app update doesn't take --channel"),
    (('app', 'rollback', '--channel', 'main'), "app rollback doesn't take --channel"),
    (('--endpoint', 'serial://none', 'app', 'check'), 'app works without a device; omit --endpoint, --device and --lease'),
)


def refusals(cli):
    for command, error in USAGE:
        envelope = cli(*command, code=2)
        assert envelope['error'] == error, (command, envelope)
    print(f'PASS {len(USAGE)} commands refused for their arguments')


def option_refusals(cli_path):
    environment = {k: v for k, v in os.environ.items() if k != 'DRIVELINK_AGENT_TOKEN'}
    for words, error in OPTIONS:
        result = subprocess.run([str(cli_path), *words], capture_output=True, text=True, timeout=30, env=environment)
        assert (result.returncode, result.stdout, result.stderr) == (2, '', f'error: {error}\n'), (words, result)
    print(f'PASS {len(OPTIONS)} command lines refused for their options')


def app_updates(cli_path):
    """A build folder isn't an installed copy: nothing is downloaded or started."""
    for command in ('update', 'rollback'):
        result = subprocess.run([str(cli_path), '--json', 'app', command, '--yes'], capture_output=True, text=True, timeout=30)
        envelope = json.loads(result.stdout)
        assert (result.returncode, envelope['ok'], envelope['code'], envelope['exit_code']) == (5, False, 'setup', 5), envelope
    print('PASS a copy without a setup refuses to update itself')


def system(cli):
    """The system operations that need a vdev of their own."""
    assert cli('link-confirm')['outcome'] == 'no_trial'
    cli('name', 'bench')
    cli('set', '0:0:4=300')
    cli('add', PID, 'gone')
    cli('save')
    cli.reboot(save=False)
    assert (cli('get', '0:0:4')['typed_values'], len(cli('instances'))) == ([300], 3)
    assert cli('factory-reset')['ok']
    assert cli.connect()['name'] == ''
    assert (cli('get', '0:0:4')['typed_values'], len(cli('instances'))) == ([200], 2)
    print('PASS factory-reset and link-confirm')


def group_refusals(cli, target, action):
    """Refusals that need command group 0 (one ref, a watchdog of 1000 ms) or an action with two arguments."""
    test = (0, target, 'step', 0, .1, 0, 0, 700, 1)
    period = 'period must be less than half watchdog_ms, and count must be positive'
    test_period = 'positive timeout/period required; period must be less than half watchdog_ms'
    refused = (
        (('cmd-run', 0, 500, 5), period),
        (('cmd-run', 0, 0, 5), period),
        (('cmd-run', 0, 10, 0), period),
        (('keepalive', 0, 500, 5), period),
        (('testgen-run', 0, 500, 1000, *test), test_period),
        (('testgen-run', 0, 0, 1000, *test), test_period),
        (('testgen-run', 0, 20, 0, *test), test_period),
        (('testgen-run', 1, 20, 1000, *test), 'command group is not configured'),
        (('cmd-send', 0, 1, 0, 0), 'command values must match the configured refs'),
        (('cmd-run', 0, 10, 5, 0, 0), 'command values must match the configured refs'),
        (('action', action, '--blob'), '--blob requires hex bytes once'),
        (('action', action, '--blob', '00', '--blob', '00'), '--blob requires hex bytes once'),
        (('action', action, 'true', 'true', 'true'), 'too many action arguments'),
        (('action', action, 'true'), 'wrong action argument count'),
    )
    for command, error in refused:
        envelope = cli(*command, code=2)
        assert envelope['error'] == error, (command, envelope)
    status = cli('status')
    assert (status['arm_state'], status['last_disarm_reason']) == (0, 0), ('a refused command armed the device', status)
    print(f'PASS {len(refused)} commands refused with a configured group, none of which armed')


def testgen_wait(cli):
    """`testgen-wait` on a test that still runs returns the event of its end (feedback 509)."""
    motor = cli('add', MOCK_ACT, 'motor', 0)['instance']
    encoder = cli('add', MOCK_FB, 'encoder', 0)['instance']
    pid = f"{PID}:{cli('add', PID, 'pid', 0)['instance']}"
    motor_id = (MOCK_ACT << 8) | motor
    cli('set', f'{MOCK_FB}:{encoder}:1={motor_id}', f'{pid}:1={motor_id}', f'{pid}:2={(MOCK_FB << 8) | encoder}')
    # 10 Hz: STATUS then nearly always tells the end before the event does.
    cli('set', '0:0:4=1000', '5:0:1=10', '5:1:1=10')
    cli.reboot()
    cli('cmd-config', 0, 0, f'{pid}:514')
    group_refusals(cli, f'{pid}:514', f'{MOCK_ACT}:{motor}:770')
    watched = []
    for _ in range(10):
        done = testgen_attempt(cli, f'{pid}:514')
        if done:
            watched.append(done)
        if len(watched) == 3:
            break
    # One may lack its event: a test that ended just before `testgen-wait` connected.
    events = sum(done['event'] is not None for done in watched)
    assert events and events >= len(watched) - 1, watched
    cli('disarm')
    print('PASS testgen-wait on a running test')


def testgen_attempt(cli, target):
    """What `testgen-wait` returns for a short test, or None when it had no running test to watch.

    A paused vdev can disarm at any point here.
    """
    cli('disarm')
    cli('status')  # a START is refused until the last test's event is out: vdev sends it before a STATUS frame
    cli('ack-fault')
    if cli.outcome('arm')[0]:
        return None
    code, started = cli.outcome('testgen-start', 0, target, 'step', 0, .1, 0, 0, 700, 1)
    if code:
        assert started['detail'] in (42, 46), started  # DisarmRaced, WrongState: not armed any more
        return None
    if cli('testgen-status', 0)['state'] != 'running':
        return None  # its event may have gone to an earlier command
    done = cli('testgen-wait', 0)
    assert (done['status']['run'], done['status']['state']) == (started['data']['run'], 'done'), done
    if done['event']:
        assert (done['event']['run'], done['event']['reason']) == (started['data']['run'], done['status']['reason']), done
    return done


def ota_confirm(cli):
    """An image left on trial with --no-confirm stays after `ota-confirm`."""
    info = cli('info')
    with tempfile.TemporaryDirectory(prefix='ota-confirm-') as folder:
        image = Path(folder) / 'candidate.bin'
        image.write_bytes(ota_fixture(5, 'native-candidate', 4096, board_id=info['board_id'],
                                      hwcaps_hash=info['hwcaps_hash'], image=info['image']))
        uploaded = cli('ota-upload', image, '--no-confirm', timeout=60)
    assert uploaded['rebooted'] and not uploaded['confirmed'] and cli('ota-status')['pending_confirm'], uploaded
    assert cli('ota-confirm') == {'confirmed': True}
    confirmed = cli('ota-status')
    assert not confirmed['pending_confirm'], confirmed
    cli.reboot(save=False)
    assert cli('ota-status')['elf_sha256'] == confirmed['elf_sha256'], 'the confirmed image was rolled back'
    print('PASS ota-confirm')


def rom_loader(cli, vdev):
    """The device accepts reboot-to-loader and leaves its firmware: for vdev, a clean end with a code of its own."""
    assert cli('reboot-to-loader') == {'ok': True, 'result': 0}
    assert vdev.wait_exit() == ROM_LOADER_EXIT
    assert 'ROM loader' in vdev.stderr_tail
    cli.endpoint = vdev.restart()
    assert cli('diag-info')['reset_reason'] == 0, 'the way to the ROM loader counted as a crash'
    print('PASS reboot-to-loader')


def run(cli_path, vdev_path):
    option_refusals(cli_path)
    app_updates(cli_path)
    with Vdev(vdev_path) as vdev:
        cli = Device(cli_path, vdev.endpoint)
        refusals(cli)
        system(cli)
        testgen_wait(cli)
        ota_confirm(cli)
        rom_loader(cli, vdev)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cli', required=True)
    ap.add_argument('--vdev', required=True)
    options = ap.parse_args()
    run(options.cli, options.vdev)
