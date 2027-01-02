"""Deterministic wire replay for CLI output goldens and CLI parsing contracts.

The event, action, capture and CSV fixtures were recorded with the unmodified
2793125 CLI. The info, types, items, get/set and error fixtures replace
cli_golden.py. The synthetic descriptor is served by the peer; it is not a
module definition in host code, so protocol/defs changes do not touch these
goldens, and the recorded protocol_version is a placeholder, so a core version
bump does not either. The parsing contracts are asserted, not recorded, because
their wording belongs to the argument parser. Argument errors pass whether the
CLI rejects them before connecting or after.
"""
import argparse
import json
import os
from pathlib import Path
import re
import select
import socket
import signal
import struct
import subprocess
import sys
import threading
import time

if os.name != 'nt':
    import tty

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'firmware/test/uart_comm'))
from protocol import CORE_PROTOCOL_VERSION as V, DIAG_PROTOCOL_VERSION as D, encode_frame


def pack(fmt, *args):
    return struct.pack('<' + fmt, *args)


def string(value):
    data = value.encode()
    return pack('H', len(data)) + data


def exact(peer, count):
    data = bytearray()
    while len(data) < count:
        chunk = peer.recv(count - len(data))
        if not chunk:
            raise EOFError()
        data.extend(chunk)
    return bytes(data)


INFO = (pack('B', V) + string('replay') + string('0123456789abcdef') + pack('IIHBBB', 123, 4096, 1024, 2, 0, 0)
        + bytes.fromhex('0602444c00000100') + pack('IBBHIB', 0, 1, 2, 1, 123, 1) + pack('B', 7) + b'esp32s3' + pack('B', 3))
REF = pack('BBH', 112, 0, 1)
CAPTURE = (pack('BBBHIIB', 3, 1, 0, 1, 2, 1, 0) + bytes(4) + pack('BIIIIQB', 0, 0, 2, 1, 1000, 42, 1) + REF)
EVENTS = [
    (128, pack('BBHQBBBBBB', V, 7, 65535, 123456, 1, 3, 2, 11, 22, 2) + pack('BIBIB', 3, 5, 19, 9, 4)),
    (193, pack('BBIIB', V, 1, 2, 1, 2)),
    (193, pack('BB BIB', V, 2, 3, 99, 2)),
    (192, pack('BHBBQBBBHBiII', D, 65535, 1, 0, 123, 2, 112, 7, 42, 1, -1, 99, 101)),
    (192, pack('BHBBQB BBHII', D, 2, 2, 0, 124, 1, 112, 7, 42, 3, 9)),
    (192, pack('BHBBQBBH', D, 3, 3, 0, 125, 112, 7, 42)),
    (192, pack('BHBBQBBBB', D, 4, 4, 0, 126, 1, 2, 0, 1)),
    (224, b'\x01\xab'),
]


TYPES = pack('HHB', 2, 65535, 2) + pack('BB', 5, 0) + string('loop') + pack('BB', 112, 1) + string('replay.mock')
GAIN = 2  # a u16 parameter, 0..1000, default 100


def param_item():
    data = pack('HBBHBIII', GAIN, 0, 2, 0, 3, 0, 1000, 100)
    data += b''.join(string(s) for s in ('gain', '', 'Replay parameter', ''))
    return data + pack('BBBB', 0, 0, 0, 0)


def descriptor(action, readiness=False, params=False):
    data = pack('HBBHBIII', 2 if readiness else 1, 3 if action else 1, 255 if action else 5, 0, 0, 0, 0, 0)
    data += b''.join(string(s) for s in ('params_ready' if readiness else 'sample', 'rad', 'Replay item', ''))
    data += pack('BBBB', int(action), 3 if action and not readiness else 0, int(action and not readiness), int(action))
    if readiness:
        data += pack('B', 0) + string('ready') + string('')
    elif action:
        data += pack('B', 1) + string('argument') + string('')
        data += pack('B', 4) + string('result') + string('')
    if params:
        return pack('HHB', 2, 65535, 2) + data + param_item()
    return pack('HHB', 1, 65535, 1) + data


def run_case(cli, command, json_mode, interrupt_readiness=None, *, pending_readiness=None, params=False,
             reject=None, expect=0, boots=0):
    """`pending_readiness`: answer params_ready with 0 that many times, then 1. `boots`: that many GET_INFO meet a
    Boot event with a record behind it instead of a reply."""
    readiness = interrupt_readiness is not None or pending_readiness is not None
    listener = socket.socket()
    listener.bind(('127.0.0.1', 0))
    listener.listen(1)
    listener.settimeout(.2)  # poll, so the worker sees the CLI exit without a connection
    errors = []
    process = None
    child_ready = threading.Event()
    cli_done = threading.Event()
    disarmed = threading.Event()
    started = threading.Event()
    gain = [100]  # the parameter's default, then the last value set

    def connect():
        deadline = time.monotonic() + 10
        while True:
            try:
                return listener.accept()[0]
            except TimeoutError:
                if cli_done.is_set() or time.monotonic() > deadline:
                    return None

    def serve():
        readiness_calls = infos = 0
        try:
            peer = connect()
            if peer is None:
                # A usage error may be found before connecting (CLI11 does).
                if not (cli_done.is_set() and expect == 2):
                    raise AssertionError(('the CLI never connected', command))
                return
            with peer:
                peer.settimeout(10)
                while True:
                    header = exact(peer, 7)
                    data = exact(peer, int.from_bytes(header[4:6], 'little') + 2)[:-2]
                    if 160 <= header[3] <= 191:
                        continue  # unacknowledged keepalive before START
                    family, op = data[2:4]
                    if (family, op) == (1, 1):
                        infos += 1
                        if infos <= boots:
                            peer.sendall(encode_frame(*EVENTS[6]) + encode_frame(*EVENTS[3]))
                            continue
                        body = INFO
                    elif (family, op) == (6, 4):
                        body = CAPTURE
                    elif (family, op) == (6, 5):
                        body = pack('IHII', 0, 2, 0x3fc00000, 0xc0000000)
                    elif (family, op) == (3, 1):
                        body = TYPES
                    elif (family, op) == (3, 2):
                        body = descriptor(command[0] == 'action' or readiness, readiness=readiness, params=params)
                    elif reject and (family, op) == reject[:2]:
                        # A refused request: result and detail in the reply header.
                        peer.sendall(encode_frame(65, bytes([V, data[1], family, op, reject[2], reject[3]])))
                        continue
                    elif (family, op) == (4, 2):
                        count = data[4]
                        if params:
                            assert count == 1 and data[5:9] == pack('BBH', 112, 0, GAIN), data.hex()
                            gain[0] = int.from_bytes(data[9:13], 'little')
                        body = pack('B', count) + b''.join(data[9 + 8 * i:13 + 8 * i] for i in range(count))
                    elif (family, op) == (8, 1):
                        if readiness:
                            assert data[4:8] == pack('BBH', 112, 0, 2), data.hex()
                            readiness_calls += 1
                            ready = readiness_calls == 1 if interrupt_readiness else readiness_calls > pending_readiness
                            body = pack('IIIIH', int(ready), 0, 0, 0, 0)
                            if readiness_calls == 2 and interrupt_readiness == 'boot':
                                # Boot invalidates the pending readiness request.
                                peer.sendall(encode_frame(192, pack('BHBBQI', D, 0, 4, 0, 0, 123)))
                                continue
                            if readiness_calls == 2 and interrupt_readiness == 'sigint':
                                assert child_ready.wait(timeout=5)
                                os.kill(process.pid, signal.SIGINT)
                                time.sleep(.05)
                        else:
                            body = pack('IIIIH', 0xffffffff, 0, 0, 0, 2) + b'\xab\xcd'
                    elif (family, op) == (4, 1) and params:
                        assert data[4] == 1 and data[5:9] == pack('BBH', 112, 0, GAIN), data.hex()
                        body = pack('BI', 1, gain[0])
                    elif (family, op) == (4, 1):
                        body = pack('BI', 1, 1000) if data[4] == 1 else pack('BIII', 3, 0 if command[0] == 'testgen-run' else 1,
                                                                                      1 if command[0] == 'testgen-run' else 0, 64)
                    elif (family, op) == (5, 6):
                        if command[0] == 'testgen-run':
                            body = pack('HHB BBBBBHB', 1, 65535, 1, 1, 0, 1, 0, 4, 1, 0)
                        else:
                            body = pack('HHB BBBBBHB', 1, 65535, 1, 0, 0, 3, 0, 4, 1, 1) + REF
                    elif (family, op) in ((1, 2), (1, 3)):
                        body = b''
                        if op == 3:
                            disarmed.set()
                    elif (family, op) == (7, 1):
                        assert not interrupt_readiness, 'testgen started after cancellation'
                        if pending_readiness is not None:
                            assert readiness_calls > pending_readiness, 'testgen started before readiness'
                            started.set()
                            peer.sendall(encode_frame(65, bytes([V, data[1], family, op, 0, 0]) + pack('I', 99)))
                            continue
                        # START is in flight, and no STATUS has been read.
                        child_ready.wait(timeout=5)
                        os.kill(process.pid, signal.SIGINT)
                        time.sleep(.05)
                        body = pack('I', 99)
                    else:
                        raise AssertionError((family, op, data.hex()))
                    peer.sendall(encode_frame(65, bytes([V, data[1], family, op, 0, 0]) + body))
                    # Boot cases already sent their events before this GET_INFO reply.
                    if (family, op) == (1, 1) and not boots and command[0] in ('events', 'status'):
                        for kind, event in (EVENTS if command[0] == 'events' else EVENTS[:1]):
                            peer.sendall(encode_frame(kind, event))
                    if (family, op) == (3, 2) and command[0] in ('sub-stream', 'sub-csv'):
                        peer.sendall(encode_frame(129, pack('BBHQI', V, 4, 65535, 77, 0x3fc00000)))
        except (EOFError, ConnectionResetError):
            pass
        except Exception as error:
            errors.append(error)
        finally:
            listener.close()

    worker = threading.Thread(target=serve, daemon=True)
    worker.start()
    try:
        process = subprocess.Popen([cli, '--endpoint', f'tcp://127.0.0.1:{listener.getsockname()[1]}',
                                    *(['--json'] if json_mode else []), *command],
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        child_ready.set()
        stdout, stderr = process.communicate(timeout=15)
        result = subprocess.CompletedProcess(process.args, process.returncode, stdout, stderr)
    finally:
        if process is not None and process.poll() is None:
            process.kill()
            process.communicate(timeout=5)
        cli_done.set()
        worker.join(timeout=11)
        listener.close()
    assert not worker.is_alive(), 'replay worker did not stop'
    assert not errors, errors
    assert started.is_set() == (pending_readiness is not None), 'testgen START'
    if command[0] == 'testgen-run':
        assert disarmed.is_set(), 'interrupted START did not send DISARM'
    assert result.returncode == (6 if interrupt_readiness else expect), (command, result.stdout, result.stderr)
    output = [json.loads(line) for line in result.stdout.splitlines()] if json_mode else result.stdout
    if command[0] == 'info' and expect == 0:
        output = version_placeholder(output, json_mode)
    return dict(command=command, json=json_mode, stdout=output, stderr=result.stderr, code=result.returncode)


def version_placeholder(output, json_mode):
    """Check info's protocol_version, then record it as a placeholder so a
    core version bump doesn't need a re-record."""
    if json_mode:
        data = output[0]['data']
        assert data['protocol_version'] == V, data
        data['protocol_version'] = '<protocol_version>'
        return output
    line = f'protocol_version: {V}\n'
    assert output.count(line) == 1, output
    return output.replace(line, 'protocol_version: <protocol_version>\n')


# cli_golden cases moved here: (command, run_case options), each in both modes.
FORMAT_CASES = [
    (['info'], {}),
    (['types'], {}),
    (['items', '112'], dict(params=True)),
    (['get', '112:0:2'], dict(params=True)),
    (['set', '112:0:2=200'], dict(params=True)),
    (['get', '112:0:9'], dict(params=True, expect=2)),            # unknown item
    (['set', '112:0:2=oops'], dict(params=True, expect=2)),      # unparsable value
    (['set', '112:0:1=1'], dict(params=True, expect=2)),         # a signal, not a parameter
    (['arm'], dict(reject=(1, 2, 1, 41), expect=5)),             # device refusal
    (['unknown-command'], dict(expect=2)),
]


def run_offline(cli, *args, env=None, unset=()):
    """Run the CLI with no device behind the endpoint: for argv errors only."""
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    environment = {key: value for key, value in os.environ.items() if key not in unset}
    run = subprocess.run([cli, *[a.replace('{port}', str(port)) for a in args]], capture_output=True, text=True,
                         timeout=15, env={**environment, **(env or {})})
    return run


def check_parsing(cli):
    """Parsing contracts that must survive a parser swap (CLI11): exit codes,
    the JSON error envelope and which option an error names. Not byte goldens."""
    endpoint = 'tcp://127.0.0.1:{port}'
    checks = 0

    def usage(run, *needles, json_mode=False):
        nonlocal checks
        checks += 1
        assert run.returncode == 2, (run.args, run.returncode, run.stdout, run.stderr)
        if json_mode:
            body = json.loads(run.stdout)
            assert body['ok'] is False and body['exit_code'] == 2, body
            text = body['error']
        else:
            assert run.stdout == '', run.stdout
            text = run.stderr
        for needle in needles:
            assert needle in text, (needle, text)

    # Global options.
    usage(run_offline(cli, '--endpoint'), '--endpoint')                           # missing value
    usage(run_offline(cli, '--json', '--endpoint'), '--endpoint', json_mode=True)  # JSON envelope for usage
    usage(run_offline(cli, 'info'), '--endpoint')                                  # endpoint required
    usage(run_offline(cli, '--endpoint', endpoint, '--timeout-ms', 'x', 'info'))  # bad number
    usage(run_offline(cli, '--endpoint', endpoint, '--lease', 'info'), '--lease')  # --lease needs --device
    usage(run_offline(cli, '--endpoint', 'serial://COM9', '--device', 'bench', 'info'), '--device')
    usage(run_offline(cli, '--endpoint', endpoint, '--device', 'bench', 'info', unset=('DRIVELINK_AGENT_TOKEN',)),
          'DRIVELINK_AGENT_TOKEN')
    # With the token from the environment, parsing passes and the connection
    # fails: exit 3 (ErrorKind::Connection), not a usage error or a crash.
    with_token = run_offline(cli, '--endpoint', endpoint, '--device', 'bench', 'info',
                             env={'DRIVELINK_AGENT_TOKEN': 'replay-token'})
    assert with_token.returncode == 3, ('token from the environment', with_token.returncode, with_token.stderr)
    checks += 1
    # --help: exit 0, the command list on stdout, and a JSON form. Commands are
    # matched as whole names, not by today's layout; a hyphen joins a name, so
    # 'config' must not match 'capture-config'.
    help_text = run_offline(cli, '--help')
    assert help_text.returncode == 0 and help_text.stderr == '', help_text
    for command in ('info', 'get', 'config', 'ota-upload', 'capture-config', 'testgen-run'):
        assert re.search(rf'(?<![\w-]){re.escape(command)}(?![\w-])', help_text.stdout), command
    help_json = run_offline(cli, '--json', '--help')
    body = json.loads(help_json.stdout)
    assert help_json.returncode == 0 and body['ok'] is True and 'help' in body['data'], body
    checks += 2
    # Command arguments: wrong counts are usage errors in both modes.
    for mode in (False, True):
        for command, needle in ((['items'], 'items'), (['enums', '112'], 'enums'),
                                (['sub-enable', '0', 'maybe'], 'true or false'),
                                (['info', '--timeout-ms', '5'], 'info')):  # global option after the command
            result = run_case(cli, command, mode, params=True, expect=2)
            text = result['stdout'][0]['error'] if mode else result['stderr']
            assert needle in text, (command, text)
            if mode:
                assert result['stdout'][0]['exit_code'] == 2, result
            checks += 1
    return checks


DISARM_FRAME, GET_INFO_FRAME = (3, 1, 3), (1, 1, 1)  # message type, family, op
OLDER = f'incompatible core protocol v{V - 1}; expected v{V}'


def run_starved(cli, command, answers, serial=False):
    """Run `command` against a device whose config task is starved: it never
    answers GET_INFO, and link RX alone serves DISARM. `answers`: 'disarm',
    'older' (a device of another core version, which refuses every request), a
    core version (a device that speaks it, and answers DISARM and OTA ABORT in it),
    'close' (the connection drops instead) or 'nothing'.
    `serial` uses a pseudo-terminal, where the CLI also has to find the rate.
    Returns the finished process and the (type, family, op) of every frame."""
    frames, errors = [], []
    done = threading.Event()
    if serial:
        master, slave = os.openpty()
        tty.setraw(slave)  # and keep it open: the CLI's close is then no error here
        endpoint = f'serial://{os.ttyname(slave)}'
        close = [lambda: os.close(master), lambda: os.close(slave)]
    else:
        listener = socket.create_server(('127.0.0.1', 0))
        listener.settimeout(.1)
        endpoint = f'tcp://127.0.0.1:{listener.getsockname()[1]}'
        close = [listener.close]

    def connect():
        if serial:
            return (lambda: os.read(master, 4096)), (lambda data: os.write(master, data)), master
        while not done.is_set():
            try:
                peer = listener.accept()[0]
            except TimeoutError:
                continue
            close.append(peer.close)
            return (lambda peer=peer: peer.recv(4096)), peer.sendall, peer
        return None

    def serve():
        try:
            link = connect()
            if link is None:
                return
            read, write, handle = link
            data = b''
            while True:
                if not select.select([handle], [], [], .1)[0]:
                    if done.is_set():
                        return
                    continue
                chunk = read()
                if not chunk:
                    return
                data += chunk
                while len(data) >= 7 and len(data) >= (size := 9 + int.from_bytes(data[4:6], 'little')):
                    kind, payload, data = data[3], data[7:size - 2], data[size:]
                    frames.append((kind, *payload[2:4]))
                    if isinstance(answers, int):
                        write(encode_frame(65, bytes([answers, payload[1], *payload[2:4], 0, 0] if payload[0] == answers
                                                     else [answers, 0, 255, 255, 1, 10])))
                        continue
                    if frames[-1] != DISARM_FRAME and (answers != 'older' or kind not in (1, 3)):
                        continue
                    if answers == 'disarm':
                        write(encode_frame(65, bytes([V, payload[1], 1, 3, 0, 0])))
                    elif answers == 'older':
                        write(encode_frame(65, bytes([V - 1, 0, 255, 255, 1, 1])))
                    elif answers == 'close':
                        handle.close()
                        return
        except ConnectionError:
            pass  # the CLI closed
        except Exception as error:
            errors.append(error)

    worker = threading.Thread(target=serve, daemon=True)
    worker.start()
    try:
        run = subprocess.run([cli, '--endpoint', endpoint, *command],
                             capture_output=True, text=True, timeout=30)
    finally:
        done.set()
        worker.join(timeout=10)
        for action in close:
            action()
    assert not worker.is_alive() and not errors, errors
    return run, frames


def check_older(cli):
    """A device of another core version refuses with sequence ID 0, whatever the
    request's was. The rate search and the version check both recognize it and
    name both versions, before anything else is sent."""
    for serial in (False, True) if sys.platform.startswith('linux') else (False,):
        run, frames = run_starved(cli, ['--json', 'arm'], 'older', serial)
        body = json.loads(run.stdout)
        assert run.returncode == body['exit_code'] == 6 and body['error'] == OLDER, (run, frames)
        assert 'outcome_unknown' not in body and set(frames) == {GET_INFO_FRAME}, (body, frames)
        assert serial or len(frames) == 1, frames


def check_versions(cli):
    """What a device of another version can do: a newer one nothing, v12 (v0.2.0 to v0.3.2) an update and DISARM."""
    for serial in (False, True) if sys.platform.startswith('linux') else (False,):
        for version, hint, command in ((V + 1, '; update DriveLink first', 'info'), (V + 1, '; update DriveLink first', 'ota-status'),
                                       (12, '; only a firmware update is possible', 'arm')):
            run, frames = run_starved(cli, ['--json', command], version, serial)
            body = json.loads(run.stdout)
            assert run.returncode == body['exit_code'] == 6, (run, frames)
            assert body['error'] == f'incompatible core protocol v{version}; expected v{V}{hint}', body
            assert set(frames) == {GET_INFO_FRAME}, frames
        # The rate search finds the version as well as the rate.
        run, frames = run_starved(cli, ['--json', 'disarm'], 12, serial)
        assert run.returncode == 0 and set(frames) == {DISARM_FRAME}, (run, frames)
        assert len(frames) >= 3 if serial else len(frames) == 2, frames


def check_disarm(cli):
    """disarm needs no GET_INFO reply, and says when its outcome is unknown."""
    for serial in (False, True) if sys.platform.startswith('linux') else (False,):
        # On a serial port the DISARM that finds the rate comes first. One whose
        # answer this process gives too late is followed by another.
        run, frames = run_starved(cli, ['--json', 'disarm'], 'disarm', serial)
        assert run.returncode == 0 and json.loads(run.stdout)['ok'] is True, (run, frames)
        assert set(frames) == {DISARM_FRAME}, frames
        assert len(frames) >= 2 if serial else len(frames) == 1, frames

        run, frames = run_starved(cli, ['--timeout-ms', '300', '--json', 'disarm'], 'nothing', serial)
        body = json.loads(run.stdout)
        assert run.returncode == body['exit_code'] == 4 and body['outcome_unknown'] is True, (run, frames)
        assert 'may still be armed' in body['error'], body
        assert set(frames) == {DISARM_FRAME} and (len(frames) > 1) == serial, frames

        run, frames = run_starved(cli, ['--json', 'disarm'], 'older', serial)
        body = json.loads(run.stdout)
        assert run.returncode == body['exit_code'] == 6 and OLDER in body['error'], (run, frames)
        assert 'refused DISARM' in body['error'] and 'outcome_unknown' not in body, body
        assert set(frames) == {DISARM_FRAME} and (serial or len(frames) == 1), frames

        # Bad arguments are found before anything is sent.
        run, frames = run_starved(cli, ['disarm', 'now'], 'disarm', serial)
        assert run.returncode == 2 and not frames, (run, frames)

    run, frames = run_starved(cli, ['--json', 'disarm'], 'close')
    body = json.loads(run.stdout)
    assert run.returncode == body['exit_code'] == 3 and body['outcome_unknown'] is True, (run, frames)
    assert 'may still be armed' in body['error'] and frames == [DISARM_FRAME], (body, frames)
    run = run_offline(cli, '--endpoint', 'tcp://127.0.0.1:{port}', '--json', 'disarm')
    body = json.loads(run.stdout)
    assert run.returncode == 3 and 'sent no DISARM' in body['error'] and 'outcome_unknown' not in body, run
    run, _ = run_starved(cli, ['--timeout-ms', '300', 'disarm'], 'nothing')
    assert run.returncode == 4 and run.stdout == '' and 'may still be armed' in run.stderr, run
    # Every other command still reads the version first and sends nothing without it.
    run, frames = run_starved(cli, ['--timeout-ms', '300', '--json', 'arm'], 'disarm')
    assert run.returncode == 4 and 'outcome_unknown' not in json.loads(run.stdout), run
    assert set(frames) == {GET_INFO_FRAME}, frames


def check_boot(cli):
    """A device that boots while `events` connects: the records of the boot follow its Boot event at once, so they
    must come from the session that saw it. Any other command fails, and so does `events` on a boot loop."""
    seen = run_case(cli, ['events', '4'], True, boots=2)['stdout']
    assert [event['data'].get('kind') for event in seen] == [4, 1, 4, 1], seen
    assert seen[1]['data']['arg0'] == 99, seen
    for command, boots in ((['info'], 1), (['events', '4'], 4)):
        failed = run_case(cli, command, True, boots=boots, expect=6)['stdout']
        assert [line['error'] for line in failed] == ['device reboot during request'], failed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cli', required=True)
    ap.add_argument('--record', action='store_true')
    args = ap.parse_args()
    actual = []
    for mode in (False, True):
        for command in (['events', '8'], ['status'], ['capture-read'], ['action', '112:0:1', '7', '--blob', '12'], ['sub-stream', '0']):
            actual.append(run_case(args.cli, command, mode))
    for command in (['capture-read', '--csv'], ['sub-csv', '0', '1']):
        actual.append(run_case(args.cli, command, False))
    for mode in (False, True):
        for command, options in FORMAT_CASES:
            actual.append(run_case(args.cli, command, mode, **options))
    fixture = Path(__file__).with_name('fixtures') / 'cli-replay.json'
    if args.record:
        fixture.write_text(json.dumps(actual, indent=2) + '\n', encoding='utf-8')
    else:
        expected = json.loads(fixture.read_text(encoding='utf-8'))
        assert len(expected) == len(actual), (len(expected), len(actual), 'run --record after adding a case')
        for before, after in zip(expected, actual, strict=True):
            assert before == after, (before, after)
    run = ['testgen-run', '0', '100', '1000', '0', '112:0:1', 'step', '0', '.1', '0', '0', '1000', '1']
    for interruption in (('boot',) if os.name == 'nt' else ('boot', 'sigint')):
        result = run_case(args.cli, run, True, interrupt_readiness=interruption)
        assert len(result['stdout']) == 1, result
        assert result['stdout'][0]['error'] == 'testgen start cancelled while waiting for parameters', result
    waited = run_case(args.cli, ['testgen-start', *run[4:]], True, pending_readiness=2)
    assert waited['stdout'] == [{'ok': True, 'data': {'loop': 0, 'run': 99}}], waited
    if os.name != 'nt':
        # POSIX allows deterministic SIGINT to just this process. Assert the
        # established pre-refactor null-status contract and successful DISARM.
        interrupted = run_case(args.cli, run, True)
        assert interrupted['stdout'] == [{'ok': True, 'data': {'status': None, 'interrupted': True}}], interrupted
    check_boot(args.cli)
    contracts = check_parsing(args.cli)
    check_disarm(args.cli)
    check_older(args.cli)
    check_versions(args.cli)
    print(f'PASS {len(actual)} deterministic CLI replay outputs (events, action, capture, subscription, CSV, '
          f'info, types, items, get/set and errors), {contracts} parsing contracts, disarm on a starved device and the refusals of other core versions')


if __name__ == '__main__':
    main()
