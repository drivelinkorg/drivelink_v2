"""The device's diagnostics reporter, as vdev runs it (simulation/D-76)."""
from __future__ import annotations

import struct
import sys

import pytest

from bench import Device, Vdev
from bench.scenario import send
from bench.wait import wait_until
from raw_connection import DIAG_EVENT, RawConnection, core_request
from protocol import encode_frame

SYSTEM, GET_INFO = 1, 1  # command family and operation
OK = 0
RECORD, CLEARED, BOOT = 1, 3, 4  # event kinds
UART_COMM, CRC_ERROR = 2, 1  # a source and its code
CORE, LOOP_STALLED = 4, 0x104
OCCURRED, ACTIVE = 1, 2  # state bits of an entry
COUNTER_PERIOD = '0:0:32'  # diag.counter_period_ms


def entry(cli, source, code):
    return next((e for e in cli('diag-entries') if (e['source'], e['code']) == (source, code)), None)


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_link_errors_are_counted(bench):
    """A frame with a wrong CRC appears among the diagnostic counters."""
    with Vdev(bench.vdev_path) as vdev:
        cli = Device(bench.cli_path, vdev.endpoint)
        cli('set', f'{COUNTER_PERIOD}=100')
        assert entry(cli, UART_COMM, CRC_ERROR) is None
        kind, payload = core_request(1, SYSTEM, GET_INFO)
        broken = bytearray(encode_frame(kind, payload))
        broken[-1] ^= 1
        with RawConnection(vdev.endpoint) as raw:
            raw.send_bytes(bytes(broken))
            raw.send(core_request(2, SYSTEM, GET_INFO))
            assert raw.answers(1, timeout=5) == [(2, OK, 0)]
        counted = wait_until(lambda: entry(cli, UART_COMM, CRC_ERROR), 'the CRC error among the counters')
        assert (counted['count'], counted['state']) == (1, OCCURRED), counted


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_condition_comes_and_goes(bench, tmp_path):
    """A condition sends a Record when it starts and Cleared when it ends. No Boot event comes first (simulation/D-75)."""
    control = tmp_path / 'scenario'
    with Vdev(bench.vdev_path, '--scenario-file', control) as vdev, RawConnection(vdev.endpoint) as raw:
        raw.send(core_request(1, SYSTEM, GET_INFO))
        assert raw.answers(1, timeout=5) == [(1, OK, 0)]
        send(control, 'fault')
        _, _, kind, _, started, _, source, instance, code = struct.unpack_from('<BHBBQBBBH', raw.reply(DIAG_EVENT))
        assert (kind, source, instance, code) == (RECORD, CORE, 0, LOOP_STALLED)
        send(control, 'fault-clear')
        _, _, kind, _, ended, source, instance, code = struct.unpack_from('<BHBBQBBH', raw.reply(DIAG_EVENT))
        assert (kind, source, instance, code) == (CLEARED, CORE, 0, LOOP_STALLED)
        assert ended > started


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_clear_keeps_an_active_condition(bench, tmp_path):
    """A Clear zeros the counts and forgets what is over. A condition that still holds stays active."""
    control = tmp_path / 'scenario'
    with Vdev(bench.vdev_path, '--scenario-file', control) as vdev:
        cli = Device(bench.cli_path, vdev.endpoint)
        send(control, 'fault')
        raised = entry(cli, CORE, LOOP_STALLED)
        assert (raised['count'], raised['state']) == (1, OCCURRED | ACTIVE), raised
        cli('diag-clear')
        kept = entry(cli, CORE, LOOP_STALLED)
        assert (kept['count'], kept['state']) == (0, ACTIVE), kept
        send(control, 'fault-clear')
        assert entry(cli, CORE, LOOP_STALLED) is None


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_reboot_forgets_the_last_boot(bench, tmp_path):
    """After a reboot no condition or count of the last boot is listed."""
    control = tmp_path / 'scenario'
    with Vdev(bench.vdev_path, '--scenario-file', control) as vdev:
        cli = Device(bench.cli_path, vdev.endpoint)
        send(control, 'fault')
        assert entry(cli, CORE, LOOP_STALLED)
        send(control, 'reboot')
        assert cli('diag-entries') == []


@pytest.mark.skipif(not sys.platform.startswith('linux'), reason='vdev has a PTY on Linux only')
@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_boot_event_for_a_client_that_stays(bench, tmp_path):
    """A client on a PTY gets one Boot event for a reboot, and none for vdev's own start (simulation/D-75)."""
    control = tmp_path / 'scenario'
    with Vdev(bench.vdev_path, '--pty', '--scenario-file', control) as vdev, RawConnection(vdev.endpoint) as raw:
        def kinds_until_fault():
            # The reporter sends Boot before all else, so one that was on its way comes before this Record.
            send(control, 'fault')
            kinds = []
            while RECORD not in kinds:
                kinds.append(raw.reply(DIAG_EVENT)[3])
            return kinds

        assert BOOT not in kinds_until_fault()
        send(control, 'reboot')
        kinds = kinds_until_fault()
        assert (kinds[0], kinds.count(BOOT)) == (BOOT, 1), kinds


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-DIAG-REPORTER',))
def test_reset_reason(bench, tmp_path):
    """The reset reason is panic after a boot that ended in a crash, and unknown otherwise (simulation/D-79)."""
    with Vdev(bench.vdev_path) as vdev:
        assert Device(bench.cli_path, vdev.endpoint)('diag-info')['reset_reason'] == 0
        vdev.restart()  # kills the running one
        cli = Device(bench.cli_path, vdev.endpoint)
        assert cli('diag-info')['reset_reason'] == 4
        cli.reboot(save=False)
        assert cli('diag-info')['reset_reason'] == 0
