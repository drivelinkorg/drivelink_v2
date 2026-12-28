"""Capture HIL tests."""
from __future__ import annotations

import pytest

import capture_smoke


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CAPTURE-MOCK',))
def test_capture_mock(device, bench):
    vdev_mode = bench.target == 'vdev'
    capture_smoke.run(
        bench.cli_path,
        device.endpoint,
        loop_rate=200 if vdev_mode else 1000,
        expect_psram=not vdev_mode,
        cli=device,
    )
