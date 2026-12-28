"""Did the watchdog reset the board once, and does its crash record name the task that hung?

Written for a board whose supervisor names the late task (multi_controller/D-119): the H723. `device` is a
`bench.cli.Device`. The verdicts come from the device's own uptime, so a slow host can't fake a reset.
"""
from __future__ import annotations

import time

from .cli import CliError
from .layout import preflight, preserve_layout

LOOP_TYPE, LOOP_PRIORITY = 5, 4
LOOP_LABEL = 'attr_loop'
STALL_MS = 10_000  # the longest BenchStall, about twice the time to the reset

KIND_WATCHDOG = 2  # protocol::CrashKind
REASON_NAMED_WATCHDOG = 6  # diag.md: the supervisor named a task
# A late task costs its supervision limit (1 s) and the loader's IWDG (about 4 s).
WINDOWS_S = 10.0  # two of these: nothing may reset the board in this time after the one reset
RESET_WAIT_S = 20.0
# From the stall to the boot after ONE reset: 1 s, 4 s and the boot. Two resets need 9 s and more.
# Not measured on the bench yet.
ONE_RESET_S = 8.0
JITTER_S = 0.5  # a CLI call between two readings


class Uptime:
    """The device's uptime against the host's clock, from a moment on (the stall)."""

    def __init__(self, device, *, clock=time):
        self.device, self.clock = device, clock
        self.since = clock.monotonic()

    def read(self, timeout=20.0):
        """(uptime, seconds from the moment to that boot; negative while no reset came)."""
        up = self.device.connect(timeout=timeout, probe='diag-info')['uptime_us'] / 1e6
        return up, self.clock.monotonic() - self.since - up

    def wait_reset(self, timeout=RESET_WAIT_S):
        """The time from the moment to the boot after the reset."""
        deadline = self.clock.monotonic() + timeout
        while True:
            _, boot = self.read(timeout=max(1.0, deadline - self.clock.monotonic()))
            if boot > 0:
                return boot
            if self.clock.monotonic() >= deadline:
                raise AssertionError(f'no reset within {timeout:g} s')
            self.clock.sleep(0.2)

    def require_steady(self, boot, seconds=WINDOWS_S):
        """No reset for `seconds` after the one that led to `boot`. Returns the uptime at the end."""
        end = self.clock.monotonic() + seconds
        while True:
            up, found = self.read()
            if abs(found - boot) > JITTER_S:
                raise AssertionError(f'the board reset again: it started {found:.1f} s after the fault, '
                                     f'and {boot:.1f} s before')
            if self.clock.monotonic() >= end:
                return up
            self.clock.sleep(1.0)


def _is_staging_busy(error):
    return (error.exit_code == 5 and isinstance(error.envelope, dict)
            and error.envelope.get('result') == 5 and error.envelope.get('detail') == 14)


def wait_record(device, timeout=RESET_WAIT_S, *, clock=time):
    """The crash record of the first boot that has one; the board may go away meanwhile."""
    deadline = clock.monotonic() + timeout
    while True:
        try:
            record = device.connect(timeout=max(1.0, deadline - clock.monotonic()), probe='crash-record')
        except CliError as error:
            # On tim5-stall, stopping TIM5 stalls core_cfg before the IWDG resets the board, so
            # core_link answers Busy/StagingBusy until the reset lands.
            if not _is_staging_busy(error) or clock.monotonic() >= deadline:
                raise
        else:
            if record['kind']:
                return record
            if clock.monotonic() >= deadline:
                raise AssertionError(f'no crash record within {timeout:g} s: nothing reset the board')
        clock.sleep(0.2)


def require_record(record, task, elf_sha):
    """GET_CRASH_RECORD names `task` for a watchdog reset of the image `elf_sha`."""
    expected = {'kind': KIND_WATCHDOG, 'reset_reason': REASON_NAMED_WATCHDOG, 'task': task,
                'elf_sha256': elf_sha.lower()}
    found = {name: record.get(name) for name in expected}
    found['elf_sha256'] = (found['elf_sha256'] or '').lower()
    if found != expected:
        raise AssertionError(f'expected the crash record {expected}, got {record}')


def loop_attribution(device, *, clock=time):
    """Stall a loop below every other task on the disarmed board: one watchdog reset, and the record names it.

    Its priority 1 leaves the rest running, so no other task is late. The saved layout is restored.
    """
    info, snapshot = preflight(device)
    if device('status')['arm_state'] != 0:
        raise AssertionError('requires a disarmed device')
    snapshot.temporary = [(LOOP_TYPE, LOOP_LABEL)]
    with preserve_layout(device, info, snapshot):
        loop = device('add', LOOP_TYPE, LOOP_LABEL)['instance']
        priority = f'{LOOP_TYPE}:{loop}:{LOOP_PRIORITY}'
        device('set', f'{priority}=1')
        device.reboot()
        if device('get', priority)['typed_values'] != [1]:
            raise AssertionError('the added loop does not run at priority 1')
        elf_sha = device('ota-status')['elf_sha256']
        uptime = Uptime(device, clock=clock)
        device('bench-stall', loop, STALL_MS)
        boot = uptime.wait_reset()
        record = device('crash-record')
        require_record(record, f'core_loop_{loop}', elf_sha)
        if boot > ONE_RESET_S:
            raise AssertionError(f'the board started {boot:.1f} s after the stall: more than one reset '
                                 f'(one takes at most {ONE_RESET_S:g} s)')
        steady = uptime.require_steady(boot)
        return {'loop': loop, 'reset_to_boot_s': round(boot, 2), 'steady_s': round(steady, 1), 'record': record}
