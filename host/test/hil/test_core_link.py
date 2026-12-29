"""The device's command link, as vdev runs it (simulation/D-59)."""
from __future__ import annotations

import struct

import pytest

from bench import Device, Vdev, wait_until
from bench.scenario import send
from raw_connection import RawConnection, core_request

SYSTEM, GROUPS = 1, 5  # command families
GET_INFO, ARM, CMD_CONFIG = 1, 2, 4
OK, BUSY = 0, 5
STAGING_BUSY = 14
QUEUE_DEPTH = 8
UNSAVED = 8  # flag of the status stream
DISARMED = 0
BY_WATCHDOG = 2  # disarm reason
MOCK, MOCK_COMMAND = 112, 512
CORE_SOURCE, USB_LINK_LOST = 4, 0x108


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-CORE-LINK',))
def test_full_command_queue(bench, tmp_path):
    """A command that finds the queue full is refused at once, and those in the queue still run in order."""
    control = tmp_path / 'scenario'
    with Vdev(bench.vdev_path, '--scenario-file', control) as vdev:
        send(control, 'slow 1000')
        with RawConnection(vdev.endpoint) as raw:
            raw.send(*(core_request(seq, SYSTEM, GET_INFO) for seq in range(1, QUEUE_DEPTH + 3)))
            refused = raw.answers(2, timeout=5)
            assert refused == [(QUEUE_DEPTH + 1, BUSY, STAGING_BUSY), (QUEUE_DEPTH + 2, BUSY, STAGING_BUSY)]
            send(control, 'slow 0')
            assert raw.answers(QUEUE_DEPTH, timeout=10) == [(seq, OK, 0) for seq in range(1, QUEUE_DEPTH + 1)]


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-CORE-LINK',))
def test_unsaved_flag(bench):
    """The status stream says whether the settings have unsaved changes."""
    with Vdev(bench.vdev_path) as vdev:
        cli = Device(bench.cli_path, vdev.endpoint)
        assert not cli('status')['flags'] & UNSAVED
        cli('name', 'unsaved')
        assert cli('status')['flags'] & UNSAVED
        cli('save')
        assert not cli('status')['flags'] & UNSAVED


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-CORE-LINK',))
@pytest.mark.parametrize(('board', 'records'), [('weact_mini_stm32h723', 1), ('esp32s3_devkit', 0)])
def test_lost_link_disarms(bench, board, records):
    """An armed H723 that loses its USB link disarms for it and records it. A UART link has no loss to see."""
    with Vdev(bench.vdev_path, '--board', board) as vdev:
        cli = Device(bench.cli_path, vdev.endpoint)
        mock = cli('add', str(MOCK), 'link_mock')['instance']
        cli('save')
        cli.reboot(save=False)
        cli('set', '0:0:4=1000')  # the watchdog that also disarms, but without a record

        with RawConnection(vdev.endpoint) as raw:
            raw.send(core_request(1, GROUPS, CMD_CONFIG, struct.pack('<BBBBBH', 0, 0, 1, MOCK, mock, MOCK_COMMAND)),
                     core_request(2, SYSTEM, ARM))
            assert raw.answers(2, timeout=5) == [(1, OK, 0), (2, OK, 0)]

        def disarmed():
            status = cli('status')
            return status if status['arm_state'] == DISARMED else None

        assert wait_until(disarmed, 'the disarm after the lost link', timeout=10)['last_disarm_reason'] == BY_WATCHDOG
        lost = [entry['count'] for entry in cli('diag-entries')
                if (entry['source'], entry['code']) == (CORE_SOURCE, USB_LINK_LOST)]
        assert lost == [1] * records
