"""Clock synchronization HIL tests."""
from __future__ import annotations

import argparse

import pytest

import time_smoke


@pytest.mark.hil(group='clock', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CLOCK',))
def test_time_sync(device, bench, evidence):
    vdev_mode = bench.target == 'vdev'
    args = argparse.Namespace(
        cli=bench.cli_path,
        endpoint=device.endpoint,
        duration=1 if vdev_mode else time_smoke.BENCH_DURATION_S,
        report=str(evidence.path('time_smoke.json')),
        traffic=vdev_mode,
        warmup_only=vdev_mode,
        jitter_us=2000.0,
        change_us=2000.0,
    )
    summary = time_smoke.run(args, cli=device)
    if isinstance(summary, dict) and 'rtt_p95_us' in summary:
        evidence.metric('rtt_p95_us', summary['rtt_p95_us'])
