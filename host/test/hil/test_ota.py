"""OTA campaign HIL tests."""
from __future__ import annotations

import pytest

from bench import Vdev
from bench.layout import note_cleanup
from bench.ota_return import reboot
import ota_smoke


@pytest.mark.hil(group='update', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-OTA-VDEV',))
def test_ota_simulated(bench):
    assert bench.vdev_path is not None
    with Vdev(bench.vdev_path) as proc:
        ota_smoke.simulated(bench.cli_path, proc.endpoint)


@pytest.mark.hil(group='update', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-OTA',), generic=True)
def test_ota_bench(device, bench, evidence):
    if not bench.ota_baseline or not bench.ota_candidate:
        evidence.defer('missing --ota-baseline/--ota-candidate')
    failure = None
    try:
        ota_smoke.run(
            bench.cli_path,
            device.endpoint,
            bench.ota_baseline,
            bench.ota_candidate,
            cli=device,
        )
    except Exception as error:
        failure = error  # a stopped run is no Exception: it goes straight to the runner's restore
    # The boot that confirmed an update has less stack left, so no other case may run in it (hw_tests/D-60).
    # A reboot would roll an unconfirmed image back: that one is left for the runner.
    try:
        if bench.board.reboot_before_tests and not device('ota-status')['pending_confirm']:
            reboot(device)
    except Exception as cleanup:
        if failure is None:
            raise
        note_cleanup(failure, cleanup)
    if failure:
        raise failure
