"""Clock synchronization HIL tests."""
from __future__ import annotations

import argparse

import pytest

import time_smoke

DURATION_S = 75  # hw_tests/D-32: no recorded run of 180 s gives another verdict in a window of 75 s


@pytest.mark.parametrize('traffic', (False, True), ids=('idle', 'traffic'))
@pytest.mark.hil(group='clock', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CLOCK',), generic=True)
def test_time_sync(request, device, bench, evidence, traffic):
    vdev_mode = bench.target == 'vdev'
    args = argparse.Namespace(
        cli=bench.cli_path,
        endpoint=device.endpoint,
        duration=1 if vdev_mode else time_smoke.LONG_DURATION_S if request.config.getoption('--long') else DURATION_S,
        report=str(evidence.path('time_smoke.json')),
        traffic=traffic,
        warmup_only=vdev_mode,
        jitter_us=2000.0,
        change_us=2000.0,
    )
    evidence.metric('time', time_smoke.run(args, cli=device))
