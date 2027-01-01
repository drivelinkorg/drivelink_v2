"""Drive the shipped CLI against a separate vdev process; no hardware needed."""
import argparse
import binascii
import itertools
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
from unittest import mock

from bench import Device, Vdev, wait_watchdog
from bench.scenario import ScenarioRefused, send
from raw_connection import RawConnection

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION
import time_smoke


def check_module_types(cli, expected):
    types = cli('types')
    services = {'system', 'loop'}
    builtins = [item['name'] for item in types if item['name'] in services]
    assert sorted(builtins) == sorted(services), types
    actual = sorted((item['type'], item['name']) for item in types if item['name'] not in services)
    assert actual == expected, (actual, expected)


def check_scenarios(path):
    """vdev confirms only the scenario actions that ran, and refuses a delayed ARM that a DISARM passed."""
    core_command, fast_disarm, core_response, system, arm, disarm = 0x01, 0x03, 0x41, 1, 2, 3
    busy, disarm_raced, invalid_argument, no_command_group = 5, 42, 1, 41
    with tempfile.TemporaryDirectory(prefix='drivelink-scenario-') as directory:
        control = Path(directory) / 'scenario'
        with Vdev(path, '--scenario-file', control) as vdev:
            sequence = itertools.count(1)
            for action, reason in (('nonsense', 'unknown action'), ('drop-set-replies 1', 'unknown action'),
                                   ('drop-set-reply', 'bad arguments'), ('drop-set-reply 33', 'bad arguments'),
                                   ('slow 1001', 'bad arguments'), ('slow 5x', 'bad arguments'),
                                   ('slow 100 200', 'bad arguments'), ('drop-set-reply 1.9', 'bad arguments'),
                                   ('slow-writes', 'bad arguments'), ('slow-writes 3001', 'bad arguments'),
                                   ('fault now', 'bad arguments'), ('loop-stall 0 8s', 'bad arguments'),
                                   ('loop-stall 9 100', 'bad arguments'),
                                   ('wires 64 1', 'bad arguments'), ('imu-motion fast', 'bad arguments'),
                                   ('i2c-fail 0 0x28 nak 1', 'bad arguments'), ('i2c-unplug 0 0x30', 'bad arguments'),
                                   ('i2c-hold 8 on', 'bad arguments'), ('i2c-hold 0 on off', 'bad arguments'),
                                   ('motor-unplug', 'bad arguments'), ('motor-unplug 32', 'bad arguments'),
                                   ('motor-replug 0 1', 'bad arguments'), ('motor-noise 1001', 'bad arguments'),
                                   ('motor-noise 5 x', 'bad arguments'), ('motor-noise 5 1 1', 'bad arguments'),
                                   ('spi-unplug 2', 'bad arguments'), ('spi-unplug 1 0', 'bad arguments'),
                                   ('spi-replug 2 4', 'bad arguments'), ('spi-replug all 1', 'bad arguments'),
                                   ('imu-noise', 'bad arguments'), ('imu-noise 10.1', 'bad arguments'),
                                   ('imu-noise -1', 'bad arguments'), ('imu-noise 1 2 3', 'bad arguments'),
                                   ('aux-outputs', 'bad arguments'), ('aux-outputs 77', 'bad arguments')):
                try:
                    vdev.scenario(control, next(sequence), action)
                except AssertionError as error:
                    assert reason in str(error), (action, error)
                else:
                    raise AssertionError(f'vdev confirmed the scenario {action!r}')

            for action in ('motor-unplug all', 'motor-replug 0', 'motor-replug all', 'motor-noise 5', 'motor-noise 0 7',
                           'spi-unplug 2 0', 'spi-replug 2 0', 'spi-unplug all', 'spi-replug all', 'imu-noise 0.5 7', 'imu-noise 0'):
                vdev.scenario(control, next(sequence), action)

            vdev.scenario(control, next(sequence), 'slow 300')
            with RawConnection(vdev.endpoint) as raw:
                def answer(seq, *frames):
                    raw.send(*frames)
                    while (reply := raw.reply(core_response))[1] != seq:
                        pass
                    return reply[2:6]

                arm_request = [(core_command, bytes([CORE_PROTOCOL_VERSION, seq, system, arm])) for seq in (1, 2, 4)]
                # Without a DISARM the delayed ARM gets as far as the missing command group.
                assert answer(1, arm_request[0]) == bytes([system, arm, invalid_argument, no_command_group])
                disarm_request = (fast_disarm, bytes([CORE_PROTOCOL_VERSION, 3, system, disarm]))
                assert answer(2, arm_request[1], disarm_request) == bytes([system, arm, busy, disarm_raced])
                # A DISARM sent as an ordinary command isn't delayed either.
                disarm_request = (core_command, bytes([CORE_PROTOCOL_VERSION, 5, system, disarm]))
                assert answer(4, arm_request[2], disarm_request) == bytes([system, arm, busy, disarm_raced])

            # The same through the answer file. Last: its sequence numbers are above those of this function.
            assert send(control, 'slow 0').endswith(' slow')
            try:
                send(control, 'nonsense')
            except ScenarioRefused as error:
                assert 'unknown action' in str(error), error
            else:
                raise AssertionError('send() accepted an unknown scenario action')
            assert not control.exists(), 'send() left the scenario file'
    print('PASS refused scenario actions, the answer file, and a delayed ARM that a DISARM passed')


def check_save_trace(cli_path, path):
    """The test trace tells slow files, a SAVE that fails and SAVEs that are late from each other."""
    core_command, core_response, system, save = 0x01, 0x41, 1, 5
    with tempfile.TemporaryDirectory(prefix='drivelink-trace-') as directory, \
            mock.patch.dict(os.environ, DRIVELINK_VDEV_TEST_TRACE='1'):
        control = Path(directory) / 'scenario'
        with Vdev(path, '--scenario-file', control) as vdev:
            cli = Device(cli_path, vdev.endpoint)

            def trace(until, seen, count=1):
                """The trace lines after the first `seen`, once `count` start with `until`: [(event, fields)]."""
                deadline = time.monotonic() + 10
                while True:
                    lines = [line for line in vdev.stderr_tail.splitlines() if line.startswith('vdev ')][seen:]
                    if sum(line.startswith(f'vdev {until} ') for line in lines) >= count:
                        break
                    assert time.monotonic() < deadline, (until, lines)
                    time.sleep(.02)
                return [(line[5:line.index(' t_us=')], dict(field.split('=', 1) for field in line.split() if '=' in field))
                        for line in lines]

            cli('save')
            plain = trace('SAVE end', 0)
            assert [event for event, _ in plain if event.startswith('SAVE')] == \
                ['SAVE start', 'SAVE entered', 'SAVE left', 'SAVE end'], plain
            left = dict(plain)['SAVE left']
            assert left['result'] == '0' and int(left['save_us']) > 0, plain

            vdev.scenario(control, 1, 'slow-writes 100')
            cli('save')
            slow = trace('SAVE end', len(plain))
            # Not the crash counter's file, which vdev writes once after 30 s.
            writes = [fields for event, fields in slow if event == 'file write slow' and fields['in_save'] == '1']
            assert writes and all(int(fields['file_us']) >= 100_000 and fields['result'] == '0' and
                                  fields['file'].endswith('.blob') for fields in writes), slow
            assert int(dict(slow)['SAVE left']['save_us']) >= 100_000 * len(writes), slow

            # Past the host's deadline, with a second SAVE behind the first. Both are late while the first is at its first file.
            vdev.scenario(control, 2, 'slow-writes 3000')
            seen = len(plain) + len(slow)
            with RawConnection(vdev.endpoint) as raw:
                raw.send((core_command, bytes([CORE_PROTOCOL_VERSION, 1, system, save])))
                trace('SAVE entered', seen)
                raw.send((core_command, bytes([CORE_PROTOCOL_VERSION, 2, system, save])))
                file = dict(trace('file write running', seen))['file write running']
                assert int(file['file_us']) >= 500_000 and file['in_save'] == '1' and file['file'].endswith('.blob'), file
                vdev.scenario(control, 3, 'slow-writes 0')
                late = [fields for event, fields in trace('SAVE late', seen, 2) if event == 'SAVE late']
                assert all(int(fields['wait_us']) >= 1_000_000 for fields in late), late
                assert int(late[0]['file_us']) > 0 and int(late[0]['files_us']) > 0, late
                assert raw.answers(2, 10) == [(1, 0, 0), (2, 0, 0)]

            cli.endpoint = vdev.restart('--fail-writes-after', '0')
            cli('save', code=5)
            failed = trace('SAVE end', 0)
            assert dict(failed)['SAVE left']['result'] != '0', failed
    print('PASS the trace of a SAVE: plain, slow files, two late ones and failed')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cli', required=True)
    ap.add_argument('--vdev', required=True)
    args = ap.parse_args()
    fixture = Path(__file__).with_name('handbook_module_types.json')
    expected_types = sorted((item['id'], item['name']) for item in json.loads(fixture.read_text(encoding='utf-8')))
    with Vdev(args.vdev, '--board', 'weact_mini_stm32h723') as vdev:
        cli = Device(args.cli, vdev.endpoint)
        info = cli('info')
        assert (info['mcu_kind'], info['board_id'], info['core_count'], info['link_transport']) == (3, 4, 1, 2)
        assert (info['image'], info['closed_groups']) == ('stm32h723', 0)
        assert info['hwcaps_hash'] and len(info['device_id']) == 24
        check_module_types(cli, expected_types)
        assert cli('get', '5:0:3')['typed_values'] == [0]
        assert cli('set', '5:0:3=1', code=5)['detail'] == 62
        # The WeAct offers a UART link beside USB (multi_controller/D-169): its settings stage over USB.
        assert cli('get', '0:0:51')['values'] == [2]  # usb_cdc, the board's default (multi_controller/D-173)
        assert cli('set', '0:0:49=42')['pending_reboot']
        cli('discard')
        assert not cli('info')['flags'] & 1
        # JSON field names of diagnostic commands no other CI test reads. The
        # keys belong to the CLI's formatting, so only a CLI change moves them.
        ref = {'type', 'instance', 'item'}
        assert set(cli('heap-stats')) == {'free_bytes', 'min_free_bytes', 'largest_free_bytes'}
        tasks = cli('task-stats')
        assert tasks and all(set(row) == {'name', 'free_bytes', 'requested', 'initial', 'initial_cpu',
                                          'effective', 'cpu'} for row in tasks), tasks
        crash = cli('crash-record')  # nothing has crashed: a Reset record
        assert crash['kind'] == 0 and set(crash) == {'reset_reason', 'kind'}, crash
        capture = cli('capture-status')
        assert set(capture) == {'state', 'configured', 'irregular', 'loop', 'divider', 'samples', 'pre_trigger',
                                'trigger', 'recorded', 'trigger_index', 'period_us', 'sample_period_us',
                                'trigger_timestamp_us', 'refs', 'state_code'}, capture
        assert set(capture['trigger']) == {'kind', 'ref', 'edge', 'value', 'kind_code'}, capture
        assert set(capture['trigger']['ref']) == ref, capture
        testgen = cli('testgen-status', '0')
        assert set(testgen) == {'loop', 'state', 'reason', 'run', 'elapsed_ms', 'repetitions', 'value', 'target',
                                'waveform', 'offset', 'amplitude', 'frequency_start', 'frequency_end',
                                'duration_ms', 'repeat'}, testgen
        assert set(testgen['target']) == ref, testgen
        placement = cli('enums', '5', '3')  # loop.core; how many values is the definitions' business
        assert placement and all(set(entry) == {'value', 'name'} for entry in placement), placement
    with Vdev(args.vdev) as vdev:
        cli = Device(args.cli, vdev.endpoint)
        info = cli('info')
        assert info['max_payload'] == 1024
        assert (info['mcu_kind'], info['board_id'], info['core_count'], info['link_transport']) == (1, 1, 2, 1)
        assert (info['image'], info['closed_groups']) == ('esp32s3', 3)  # octal PSRAM: both groups closed
        assert len(info['device_id']) == 12
        check_module_types(cli, expected_types)
        expected_version = os.environ.get('DRIVELINK_EXPECTED_VDEV_VERSION')
        if expected_version:
            assert info['firmware_version'] == expected_version, (info['firmware_version'], expected_version)
        assert cli('diag-info')['firmware_version'] == info['firmware_version']
        expected_build_id = os.environ.get('DRIVELINK_EXPECTED_VDEV_BUILD_ID')
        if expected_build_id:
            elf_sha256 = cli('ota-status')['elf_sha256']
            assert elf_sha256.lower().startswith(expected_build_id.lower()), (elf_sha256, expected_build_id)
        ping=time_smoke.ping(cli, info)
        assert ping['esp_tx_us'] >= ping['esp_rx_us']
        human_time = subprocess.run(cli.argv('time-ping', json_mode=False),
                                    capture_output=True, text=True, timeout=10, check=True)
        assert 'samples' in human_time.stdout and 'mapped_' not in human_time.stdout and 'mapping_' not in human_time.stdout
        assert len(cli('time-sync','1')['samples']) >= 3
        # Invalid pings are dropped; the first time reply must be the valid
        # one, and scanning its CRC proves the queued TX patch was finalized.
        with RawConnection(cli.endpoint) as raw:
            raw.send((2, b'\x01'), (2, struct.pack('<BH', 2, 77)), (2, struct.pack('<BH', 1, 78)))
            version,ident,rx,tx=struct.unpack('<BHQQ', raw.reply(0x42))
            assert (version,ident)==(1,78) and tx>=rx
        rejected=next(e for e in cli('diag-entries') if e['source']==4 and e['code']==0x106)
        assert rejected['count']>=2, rejected
        time_check = subprocess.run([sys.executable, str(Path(__file__).with_name('time_smoke.py')),
            '--cli', args.cli, '--endpoint', cli.endpoint, '--duration', '1', '--warmup-only', '--traffic',
            '--report', str(vdev.state/'time-dry-run.json')], capture_output=True, text=True, timeout=25)
        assert time_check.returncode == 0, (time_check.stdout, time_check.stderr)
        print(time_check.stdout, end='')
        for type_ in ('0', '112', '113', '115'):
            assert cli('items', type_)
        assert cli('codes')
        assert len(cli('instances')) == 2
        motor = cli('add', '112', 'motor')['instance']
        encoder = cli('add', '113', 'encoder')['instance']
        background = cli('add', '115', 'background', '1')['instance']
        assert len(cli('instances', 'pending')) == 5
        wiring = (112 << 8) | motor
        assert cli('set', f'113:{encoder}:1={wiring}')['pending_reboot']
        cli('save'); cli.reboot(save=False)
        assert len(cli('instances')) == 5
        assert cli('get', '5:0:1')['typed_values'] == [1000]
        assert cli('set', '5:0:1=500')['typed_values'] == [500]
        cli('save')
        cli('action', f'112:{motor}:768', '0.5')
        time.sleep(.1)
        assert cli('action', f'112:{motor}:768', '0.5')['typed_values'][0] == 0
        assert cli('action', f'112:{motor}:769', '--blob', '616263')['blob_hex'] == '616263'
        assert cli('status')['msg_type'] == 128
        # Groups persist across sessions, but never across device reboots.
        assert cli('groups')['subscription_capacity'] == 8
        sub = cli('sub-config', '0', '0', '2', f'112:{motor}:256', f'112:{motor}:512')
        assert sub == {'epoch': 1, 'channel': 129}
        sample = cli('sub-stream', '0')
        assert len(sample['typed_values']) == 2 and sample['epoch'] == 1
        cli('sub-config', '1', '1', '1', f'115:{background}:257', '5:1:256')
        age, ticks = cli('sub-stream', '1')['typed_values']
        assert age == 4294967295 and ticks > 0  # no source: an invalid age; the loop's ticks are live
        cli('sub-config', '2', '0', '1', '5:1:256', code=5)
        cli('cmd-config', '0', '0', f'112:{motor}:256', code=5)  # signals cannot be commanded
        command = cli('cmd-config', '0', '0', f'112:{motor}:512')
        assert command == {'epoch': 1, 'channel': 160}
        cli('cmd-config', '1', '0', f'112:{motor}:512', code=5)  # one writer per input
        cli('cmd-send', '0', '65535', '1.0')
        cli('cmd-send', '0', '0')  # keepalive
        cli('cmd-send', '0', '1', 'NaN', code=2)
        # F4a never arms: the command above must not alter the mock input.
        assert cli('sub-stream', '0')['typed_values'][1] == 0.0
        assert cli('get', '0:0:16', '0:0:17', '0:0:18', '0:0:19', '0:0:20')['typed_values'] == [4,16,8,8,64]
        assert cli('set', '0:0:16=1', code=5)['detail'] == 30  # Capacity: the layout has more loops
        # Desktop scheduling needs a wider stall window than a 1 kHz board.
        cli('set', '5:0:1=50', '5:1:1=50', '0:0:4=1000')
        assert cli('cmd-run', '0', '20', '8', '0.6')['sent'] == 8
        assert cli('status')['arm_state'] == 0
        assert cli('sub-stream', '0')['typed_values'][0] > 0
        assert cli('keepalive', '0', '20', '2')['sent'] == 2
        csv = subprocess.run(cli.argv('sub-csv', 0, 3, json_mode=False), capture_output=True, text=True, timeout=10)
        assert csv.returncode == 0 and csv.stdout.splitlines()[0].startswith('timestamp_us,counter,112:')
        assert len(csv.stdout.splitlines()) == 4
        cli('action', f'112:{motor}:770', 'false', 'true')
        assert cli('arm', code=5)['detail'] == 39
        cli('action', f'112:{motor}:770', 'false', 'false')
        cli('arm')
        guarded = [('save',), ('cmd-clear', '0'), ('set', '0:0:4=50'), ('action', f'112:{motor}:769')]
        for counter, command in enumerate(guarded, 1):
            # The CLI calls are separate processes. Feed only a prefix between
            # refusals so the command watchdog does not expire during the checks.
            cli('cmd-send', 0, counter)
            refusal = cli(*command, code=5)
            assert refusal['result'] == 6, (command, refusal)  # Armed
        cli('action', f'112:{motor}:770', 'true', 'true')
        assert cli('status')['arm_state'] == 2
        assert cli('arm', code=5)['detail'] == 38
        assert cli('ack-fault', code=5)['detail'] == 43
        cli('diag-clear')
        assert cli('ack-fault', code=5)['detail'] == 43
        cli('action', f'112:{motor}:770', 'true', 'false')
        assert cli('arm', code=5)['detail'] == 38
        cli('ack-fault'); cli('arm'); cli('disarm')
        assert cli('status')['arm_state'] == 0
        cli('set', '0:0:4=50'); cli('arm')
        wait_watchdog(cli)
        cli('arm'); cli('disarm')  # no ACK is needed after the watchdog
        cli('set', '5:0:1=500', '5:1:1=100', '0:0:4=200')
        cli('bench-stall', '0', '10', code=5)
        assert cli('sub-enable', '0', 'false')['epoch'] == 2
        assert cli('sub-enable', '0', 'true')['epoch'] == 3
        assert cli('sub-stream', '0')['epoch'] == 3
        cli('sub-clear', '0'); cli('sub-clear', '1'); cli('cmd-clear', '0')
        cli('diag-info'); cli('diag-entries'); cli('diag-clear')
        cli('set', '5:0:1=NaN', code=2)
        cli('bench-crash', code=5)
        human = subprocess.run(cli.argv('info', json_mode=False), capture_output=True, text=True, timeout=20)
        assert human.returncode == 0 and f'protocol_version: {CORE_PROTOCOL_VERSION}' in human.stdout
        # External process restarts load config, not just Core reconstruction.
        cli.endpoint = vdev.restart()
        assert len(cli('instances')) == 5
        assert cli('get', '5:0:1')['typed_values'] == [500]
        assert all(not group['configured'] for group in cli('groups')['groups'])
        # Commit one new-generation instance blob, then interrupt SAVE.
        # Reopening must still load the previous complete generation.
        cli.endpoint = vdev.restart('--fail-writes-after', '1')
        cli('set', '5:0:1=600')
        # The failed SAVE's envelope carries the core.NvsWriteFailed record (a blob write).
        failed = cli('save', code=5)
        assert any(record['source'] == 4 and record['code'] == 8 and record['arg1'] == 1
                   for record in failed.get('diag', [])), failed
        # Three consecutive unclean exits enter safe mode. Nothing is created.
        cli.endpoint = vdev.restart()
        assert cli('info')['flags'] & 8
        assert cli('info')['running_instances'] == 0
        assert cli('info')['loops'] == []
        assert cli('status')['overruns'] == []
        assert len(cli('instances')) == 5
        assert cli('get', '5:0:1')['typed_values'] == [500]
        cli('exit-safe-mode')
        assert cli('info')['running_instances'] == 5
        assert not cli('info')['flags'] & 8
        cli('remove', '113', str(encoder)); cli('remove', '112', str(motor)); cli('remove', '115', str(background))
        cli('save'); cli.reboot(save=False); assert len(cli('instances')) == 2
        # A second process cannot share the persistent state directory.
        other = subprocess.run(vdev.argv(), capture_output=True, text=True, timeout=10)
        assert other.returncode != 0 and 'already in use' in other.stderr
        if os.name != 'nt':
            assert vdev.stop(graceful=True) == 0
            cli.endpoint = vdev.restart('--pty')
            assert cli('info')['protocol_version'] == CORE_PROTOCOL_VERSION
            time_smoke.ping(cli, info)
            assert cli('diag-info')['reset_reason'] == 0
            cli('set', '0:0:3=100')
            # More than the PTY's kernel buffer: no external reader must
            # not permanently destroy the master or its published path.
            time.sleep(15)
            # Submit REBOOT without draining the filled slave. Its reply
            # deadline must cancel the effect and recover the same PTY,
            # rather than close the published path or run a stale handler.
            payload = bytes((CORE_PROTOCOL_VERSION, 201, 1, 8))
            header = bytes((1, len(payload), 0))
            crc = 0
            for byte in header:
                crc ^= byte
                for _ in range(8):
                    crc = ((crc << 1) ^ (0x07 if crc & 0x80 else 0)) & 255
            body = header + bytes((crc,)) + payload
            frame = b'\xaa\xaa\xaa' + body + binascii.crc_hqx(body, 0xffff).to_bytes(2, 'little')
            fd = os.open(cli.endpoint[9:], os.O_WRONLY | os.O_NOCTTY | os.O_NONBLOCK)
            try:
                assert os.write(fd, frame) == len(frame)
                time.sleep(3)
            finally:
                os.close(fd)
            assert cli('info')['protocol_version'] == CORE_PROTOCOL_VERSION
            assert cli('get', '0:0:3')['typed_values'] == [100], 'undrained REBOOT must be cancelled'
            cli('save'); cli.reboot(save=False); assert len(cli('instances')) == 2
        # A loop is an ordinary instance; its id is preserved on the wire
        # and across both protocol reboots and external process restarts.
        extra = cli('add', '5', 'third')['instance']
        assert cli('set', f'5:{extra}:2=true', f'5:{extra}:3=1')['pending_reboot']
        assert cli('set', f'5:{extra}:1=250')['pending_reboot']
        motor = cli('add', '112', 'third_motor', str(extra))['instance']
        cli('remove', '5', str(extra), code=5)
        cli('save'); cli.reboot(save=False)
        loops = cli('info')['loops']
        assert len(loops) == 3 and next(l for l in loops if l['id'] == extra)['realtime']
        assert {e['loop_id'] for e in cli('status')['overruns']} == {0, 1, extra}
        assert cli('get', f'5:{extra}:1')['typed_values'] == [250]
        cli('set', f'5:{extra}:1=400'); cli('save'); cli.reboot(save=False)
        assert cli('get', f'5:{extra}:1')['typed_values'] == [400]
        cli('remove', '112', str(motor)); cli('remove', '5', str(extra))
        cli('save'); cli.reboot(save=False); assert len(cli('instances')) == 2
        # Source params and their generated signals are discovered through
        # ordinary item descriptors; both same-loop and cross-loop samples
        # stream through the existing subscription family.
        items = {item['name']: item for item in cli('items', '115')}
        assert items['feedback']['is_source'] and items['feedback']['flags'] & 128
        assert items['feedback.value']['value_type'] == 5
        assert items['feedback.age_us']['value_type'] == 3
        assert cli('get', '0:0:21')['typed_values'] == [32]
        feedback = cli('add', '113', 'source_feedback', '0')['instance']
        producer = cli('add', '115', 'source_producer', '1')['instance']
        fusion = cli('add', '115', 'fusion', '0')['instance']
        # The feedback's position, with encoder noise so that it is not 0: the
        # fusion reads it directly and through the producer on the other loop.
        feedback_ref = (113 << 24) | (feedback << 16) | 257
        producer_ref = (115 << 24) | (producer << 16) | 260
        assert cli('set', f'115:{fusion}:1={feedback_ref}', f'115:{fusion}:2={producer_ref}',
                   f'115:{producer}:1={feedback_ref}', f'113:{feedback}:5=100')['pending_reboot']
        cli('remove', '115', str(producer), code=5)
        cli('save'); cli.reboot(save=False)
        assert cli('get', f'115:{fusion}:1', f'115:{fusion}:2')['typed_values'] == [feedback_ref, producer_ref]
        cli('sub-config', '0', '0', '10', *(f'115:{fusion}:{i}' for i in range(256,261)))
        for _ in range(20):  # noise can round to 0 in a few samples, not in all
            sample = cli('sub-stream', '0')['typed_values']
            assert sample[1] == 0
            assert abs(sample[4] - (sample[0]+sample[2])) < 1e-5
            if sample[0] and sample[2]:
                break
        assert 0 <= sample[3] < 4294967295 and sample[0] and sample[2], sample
        cli('cmd-config', '0', '0')
        cli('arm'); cli('disarm')
        assert cli('sub-stream', '0')['typed_values'][3] < 4294967295
        cli('cmd-clear', '0')
        cli('sub-clear', '0')
        cli('set', f'115:{fusion}:2=0'); cli('save'); cli.reboot(save=False)
        cli('sub-config', '0', '0', '10', f'115:{fusion}:259')
        assert cli('sub-stream', '0')['typed_values'] == [4294967295]
        cli('sub-clear', '0'); cli('remove', '115', str(fusion))
        cli('remove', '115', str(producer)); cli('remove', '113', str(feedback))
        cli('save'); cli.reboot(save=False); assert len(cli('instances')) == 2
        from motor_smoke import run as motor_smoke
        from loop_affinity_smoke import run as loop_affinity_smoke
        loop_affinity_smoke(args.cli, cli.endpoint)
        from capture_smoke import run as capture_smoke
        capture_smoke(args.cli, cli.endpoint, loop_rate=200)
        from testgen_smoke import run as testgen_smoke
        testgen_smoke(args.cli, cli.endpoint, loop_rate=50, flash_write=True)
        from ota_smoke import simulated as ota_smoke
        ota_smoke(args.cli, cli.endpoint)
        # A reboot_required system setting (test-only), over this transport:
        # staged, unsaved at a crash, then saved and rebooted.
        transport = ('--pty',) if cli.endpoint.startswith('serial://') else ()
        cli.endpoint = vdev.restart('--test-setting', *transport)
        setting = '0:0:32512'
        staged = cli('set', f'{setting}=25')
        assert staged['pending_reboot'] and staged['typed_values'] == [25], staged
        assert cli('get', setting)['typed_values'] == [10]
        assert cli('get-pending', setting)['typed_values'] == [25]
        assert cli('info')['flags'] & 1
        cli.endpoint = vdev.restart('--test-setting', *transport)
        assert cli('get-pending', setting)['typed_values'] == [10]
        cli('set', f'{setting}=25'); cli('save')
        assert cli('get', setting)['typed_values'] == [10]
        cli.reboot(save=False)
        assert cli('get', setting)['typed_values'] == [25]
        assert cli('get-pending', setting)['typed_values'] == [25]
        assert not cli('info')['flags'] & 1
        # The limits are settings too: they size the next boot. The diag
        # timing is live.
        assert cli('set', '0:0:16=6', '0:0:18=12', '0:0:23=64')['pending_reboot']
        assert not cli('set', '0:0:33=50')['pending_reboot']
        cli('save'); cli.reboot(save=False)
        assert cli('get', '0:0:16', '0:0:18', '0:0:23', '0:0:33')['typed_values'] == [6, 12, 64, 50]
        assert cli('groups')['subscription_capacity'] == 12
        assert cli('info')['capture_capacity'] == 64 * 1024
        cli('set', '0:0:16=4', '0:0:18=8', '0:0:23=4096'); cli('set', '0:0:33=20')
        cli('save'); cli.reboot(save=False)
        cli.reboot(save=False) # a clean reset: the process kills above count as crashes
        # The loop-stall scenario needs the bench stall: restart the same
        # state with --allow-crash, on the same transport.
        cli.endpoint = vdev.restart('--allow-crash', *(('--pty',) if cli.endpoint.startswith('serial://') else ()))
        motor_smoke(args.cli, cli.endpoint, stall_ms=2000)
        assert cli('types') and len(cli('instances')) == 2
        print('PASS CLI discovery, typed params, actions, status, diag, persistence, failed SAVE, crash recovery, locking and transports')
    check_scenarios(args.vdev)
    check_save_trace(args.cli, args.vdev)
    # GET_INFO reports the image name and the pin groups PSRAM keeps closed.
    for psram, image, closed in (('quad', 'esp32s3-r8-xip', 2), ('none', 'esp32s3-r2-xip', 0),
                                 ('not-found', 'esp32s3', 2)):
        with Vdev(args.vdev, '--psram', psram, '--image', image) as vdev:
            info = Device(args.cli, vdev.endpoint)('info')
            assert (info['image'], info['closed_groups']) == (image, closed), info
    print('PASS GET_INFO image name and closed pin groups')


if __name__ == '__main__':
    main()
