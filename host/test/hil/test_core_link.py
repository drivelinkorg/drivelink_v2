"""The device's command link, as vdev runs it (simulation/D-59)."""
from __future__ import annotations

import pytest

from bench import Device, Vdev
from bench.scenario import send
from raw_connection import RawConnection, core_request

SYSTEM, GET_INFO = 1, 1  # command family and operation
OK, BUSY = 0, 5
STAGING_BUSY = 14
QUEUE_DEPTH = 8
UNSAVED = 8  # flag of the status stream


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
