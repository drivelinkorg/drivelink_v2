"""Invoke the shipped CLI and preserve the distinction between refusal and uncertainty."""
from collections import deque
import json
import os
from pathlib import Path
import subprocess
import time

from .endpoints import LINK_BAUD_RATES, as_endpoint, is_serial
from .inventory import PortUnavailable

DEFAULT_TIMEOUT = 30
# The calls of a command loop. On a serial link their reads get a short request
# timeout: the library repeats a lost read, and the default 1.5 s before that
# outlasts the 1 s command watchdog (hw_tests/D-58).
LOOP_COMMANDS = ('cmd-send', 'sub-stream')
LOOP_REQUEST_TIMEOUT_MS = 300
TRANSCRIPT_LIMIT = 8 * 1024 * 1024
# Beside the transcript: one line per failed SAVE (issue 319).
SAVE_FAILURES = 'save-failures.jsonl'


def record_cli(destination, argv, **result):
    destination = destination or os.environ.get('DRIVELINK_HIL_CLI_LOG')
    if not destination:
        return
    path = Path(destination)
    if path.exists() and path.stat().st_size >= TRANSCRIPT_LIMIT:
        return
    entry = {'argv': argv, **{key: value[-8192:] if isinstance(value, str) else value
                            for key, value in result.items()}}
    with path.open('a', encoding='utf-8') as log:
        log.write(json.dumps(entry) + '\n')



class CliError(AssertionError):
    def __init__(self, command, exit_code, envelope, stderr, reason):
        self.command = command
        self.exit_code = exit_code
        self.envelope = envelope
        self.stderr_tail = stderr[-1000:]
        super().__init__((reason, command, exit_code, envelope, self.stderr_tail))

    @property
    def no_reply(self):
        """Nothing came from the device: no port, or no answer in time.

        False when it answered with anything, and when the port is there but can't be opened, as when
        another program has it: that says nothing about the device.
        """
        error = self.envelope.get('error') if isinstance(self.envelope, dict) else None
        if self.exit_code == 3:
            return not str(error).startswith('open: ')
        return self.exit_code in (None, 4)


def retryable_rejection(command, result):
    """Only explicit rejections that guarantee the command had no effect.

    A group publisher can lose its single atomic claim to the loop, and
    `arm`/`ack-fault` can hit DisarmRaced from Core::monitor()'s disarmed
    kStopping sweep or a settling disarm. `testgen-run` and `cmd-run` ARM
    before they start or send anything, and only ARM (or `ack-fault`) answers
    Busy/DisarmRaced: a START that races a disarm answers NotArmed. Unknown
    outcomes/timeouts and opaque module-action Busy responses are not retried.
    """
    if result.get('result') != 5:
        return False
    if result.get('detail') == 15:  # Withdrawn, before application
        return True
    if result.get('detail') == 42 and command[0] in ('arm', 'ack-fault', 'testgen-run', 'cmd-run'):
        return True  # DisarmRaced: kStopping sweep or settling disarm, before application
    return result.get('detail') == 14 and command[0] in (
        'sub-config', 'sub-enable', 'sub-clear', 'cmd-config', 'cmd-clear')


class Device:
    def __init__(self, cli_path, endpoint, *, transcript=None, env=None, baud=None):
        self.cli_path, self.endpoint = cli_path, endpoint
        self.baud = baud  # None: the CLI finds the rate (--baud auto)
        self.transcript = transcript
        self.env = env
        self.recent = deque(maxlen=8)  # (command, seconds) of the last calls
        self.armed_at = None  # when the last ARM was accepted

    def restore_target(self):
        """The arguments that name this board to a bench script's --restore."""
        return ['--endpoint', self.endpoint]

    def argv(self, *command, json_mode=True):
        short = is_serial(self.endpoint) and command and command[0] in LOOP_COMMANDS
        return [str(self.cli_path), '--endpoint', self.endpoint,
                *(['--baud', str(self.baud)] if self.baud else []),
                *(['--timeout-ms', str(LOOP_REQUEST_TIMEOUT_MS)] if short else []),
                *(['--json'] if json_mode else []), *map(str, command)]

    def _run(self, command, timeout):
        argv = self.argv(*command)
        began = time.monotonic()
        try:
            result = subprocess.run(argv, capture_output=True, encoding='utf-8', env=self.env,
                                    timeout=DEFAULT_TIMEOUT if timeout is None else timeout)
            record_cli(self.transcript, argv, code=result.returncode, stdout=result.stdout, stderr=result.stderr)
            if command[0] == 'arm' and result.returncode == 0:
                self.armed_at = time.monotonic()
            if command and command[0] == 'save' and result.returncode != 0:
                self._record_save_failure(command, result)
            return result
        except subprocess.TimeoutExpired as error:
            record_cli(self.transcript, argv, error='timeout; outcome unknown')
            stderr = error.stderr or ''
            if isinstance(stderr, bytes):
                stderr = stderr.decode('utf-8', errors='replace')
            raise CliError(command, None, None, stderr, 'CLI timed out; outcome unknown') from error
        except UnicodeDecodeError as error:
            record_cli(self.transcript, argv, error='invalid UTF-8')
            raise CliError(command, None, None, '', 'invalid UTF-8 from CLI') from error
        finally:
            self.recent.append((command[0], round(time.monotonic() - began, 2)))

    def _record_save_failure(self, command, result):
        """Keep a failed SAVE's diag before anything reboots or recovers the board.

        The CLI envelope's "diag" holds the records the device sent while SAVE ran
        (core.NvsWriteFailed with its error, namespace and operation); diag-info
        and diag-entries add the uptime and counts that a reboot would reset.
        """
        destination = self.transcript or os.environ.get('DRIVELINK_HIL_CLI_LOG')
        if not destination:
            return
        entry = {'time': time.time(), 'argv': self.argv(*command), 'code': result.returncode,
                 'stdout': result.stdout[-8192:], 'stderr': result.stderr[-1000:]}
        for query in ('diag-info', 'diag-entries'):
            argv = self.argv(query)
            try:
                reply = subprocess.run(argv, capture_output=True, encoding='utf-8', env=self.env,
                                       timeout=DEFAULT_TIMEOUT)
                record_cli(self.transcript, argv, code=reply.returncode, stdout=reply.stdout, stderr=reply.stderr)
                entry[query] = json.loads(reply.stdout)
            except (subprocess.TimeoutExpired, UnicodeDecodeError, json.JSONDecodeError) as error:
                entry[query] = {'error': f'{type(error).__name__}: {error}'}
        with Path(destination).with_name(SAVE_FAILURES).open('a', encoding='utf-8') as log:
            log.write(json.dumps(entry) + '\n')

    def _envelope(self, command, result, output, accepted):
        try:
            envelope = json.loads(output)
        except json.JSONDecodeError as error:
            raise CliError(command, result.returncode, None, result.stderr,
                           ('invalid CLI JSON', output[-1000:])) from error
        if (result.returncode not in accepted or not isinstance(envelope, dict)
                or envelope.get('ok') is not (result.returncode == 0)):
            raise CliError(command, result.returncode, envelope, result.stderr, 'unexpected CLI result')
        return envelope

    def __call__(self, *command, code=0, timeout=None):
        for attempt in range(10):
            result = self._run(command, timeout)
            if code == 0 and result.returncode == 5 and command[0] != 'reboot':
                envelope = self._envelope(command, result, result.stdout, (5,))
                if retryable_rejection(command, envelope) and attempt < 9:
                    time.sleep(.02)
                    continue
            break
        envelope = self._envelope(command, result, result.stdout, (code,))
        return envelope.get('data', envelope)

    def link_baud(self):
        """The device's serial rate, for `frames`; None when the endpoint has none."""
        return LINK_BAUD_RATES[self('get', '0:0:48')['typed_values'][0]] if is_serial(self.endpoint) else None

    def frames(self, command, count, *, baud=None):
        """Return the data from each successful NDJSON frame.

        At a fixed `baud` (see `link_baud`) the CLI listens as soon as the port is
        open. Without one it first finds the rate with a GET_INFO: if the device
        does not answer twice within 200 ms it tries every other rate, and misses about
        2 s of frames.
        """
        return [frame.get('data', frame) for frame in
                run_json(self.cli_path, self.endpoint, command, count, timeout=DEFAULT_TIMEOUT + count, baud=baud)]

    def outcome(self, *command, timeout=None):
        """Run a command that may be refused; return (exit code, envelope) for exit 0 or 5.

        Only rejections that guarantee no effect are retried (see retryable_rejection).
        """
        for attempt in range(10):
            result = self._run(command, timeout)
            envelope = self._envelope(command, result, result.stdout, (0, 5))
            if result.returncode == 5 and retryable_rejection(command, envelope) and attempt < 9:
                time.sleep(.02)
                continue
            return result.returncode, envelope

    def refused(self, *command):
        """Return whether the CLI explicitly refused the command (exit 5)."""
        result = self._run(command, None)
        self._envelope(command, result, result.stdout, (0, 5))
        return result.returncode == 5

    def connect(self, timeout=20, probe='info'):
        """Poll a readiness read, retrying only the expected reconnect errors.

        The last attempt gets only the time that is left and is usually cut off. The error raised is then
        the one the attempt before it ended with.
        """
        deadline = time.monotonic() + timeout
        last = None
        command = (probe,)
        while True:
            try:
                result = self._run(command, max(.001, deadline - time.monotonic()))
                envelope = self._envelope(command, result, result.stdout, (0,))
                return envelope.get('data', envelope)
            except CliError as error:
                if error.exit_code is None and last is not None:
                    raise last from error
                rebooted = (error.exit_code == 6 and isinstance(error.envelope, dict)
                            and error.envelope.get('error') == 'device reboot during request')
                if (error.exit_code not in (3, 4) and not rebooted) or time.monotonic() >= deadline:
                    raise
                last = error
            time.sleep(min(.05, max(0, deadline - time.monotonic())))

    def reboot(self, save=True, *, probe='info'):
        """Request REBOOT once, then poll the selected readiness read."""
        if save:
            self('save')
        self('reboot')
        return self.connect(probe=probe)


class CdcDevice(Device):
    """Resolve the same USB identity anew when CDC re-enumerates after reboot."""

    def __init__(self, cli_path, port_spec, *, inventory=None, **kwargs):
        super().__init__(cli_path, None, **kwargs)
        self.port_spec = port_spec
        self.inventory = inventory

    def restore_target(self):
        # Never the endpoint: it is None until the first command, and another port after a reboot.
        if self.inventory is None:
            return ['--main', 'h723']
        return ['--main', 'h723', '--inventory', str(self.inventory.path.resolve()),
                '--board', self.inventory.main.name]

    def _run(self, command, timeout):
        try:
            self.endpoint = as_endpoint(self.port_spec.resolve())
        except PortUnavailable as error:
            raise CliError(command, 3, None, '', str(error)) from error
        return super()._run(command, timeout)


def run_json(cli_path, endpoint, *command, timeout, baud=None):
    """Run an NDJSON command and return its successful envelopes."""
    device = Device(cli_path, endpoint, baud=baud)
    result = device._run(command, timeout)
    lines = [line for line in result.stdout.split('\n') if line.strip()]
    if not lines:
        raise CliError(command, result.returncode, None, result.stderr, 'CLI produced no envelopes')
    if result.returncode:
        device._envelope(command, result, lines[-1], (0,))
    return [device._envelope(command, result, line, (0,)) for line in lines]
