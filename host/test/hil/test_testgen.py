"""Test-generator HIL tests."""
from __future__ import annotations

import pytest

import testgen_smoke


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-TESTGEN-MOCK',), full_only=True)
def test_testgen_mock(device, bench, evidence):
    vdev_mode = bench.target == 'vdev'
    testgen_smoke.run(
        bench.cli_path,
        device.endpoint,
        loop_rate=50 if vdev_mode else 1000,
        report=str(evidence.path('testgen.json')),
        flash_write=vdev_mode,
        cli=device,
    )
