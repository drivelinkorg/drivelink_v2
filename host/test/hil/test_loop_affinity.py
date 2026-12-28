"""Loop placement and stack HIL tests over the firmware link."""
from __future__ import annotations

import os

import pytest

from bench import read_json, stacks
import loop_affinity_smoke


@pytest.mark.hil(group='core', needs=('bare', 'two-cores'), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-AFFINITY',))
def test_loop_affinity(device, bench, evidence):
    loop_affinity_smoke.run(bench.cli_path, device.endpoint, cli=device,
                           report=str(evidence.path('loop_affinity.json')))


def observe(device, bench, evidence):
    report = evidence.path('loop_affinity.json')
    loop_affinity_smoke.run(bench.cli_path, device.endpoint, cli=device, check_stacks=True,
                           stack_seconds=35, bench=bench.image == 'bench', report=str(report))
    free = read_json(report)['stacks']
    evidence.metric('stacks', free)
    path = os.environ.get('DRIVELINK_HIL_STACK_BASELINE')
    baseline = read_json(path)[bench.image] if path else {}
    evidence.metric('stack_baseline_seeded', bool(baseline))
    stacks.require_baseline(free, baseline)


@pytest.mark.hil(group='core', needs=('bare', 'two-cores'), image='normal', targets=('bench',),
                 checklist=('HIL-STACK-NORMAL',))
def test_loop_affinity_link(device, bench, evidence):
    observe(device, bench, evidence)


@pytest.mark.hil(group='core', needs=('bare', 'two-cores'), image='bench', targets=('bench',),
                 checklist=('HIL-STACK-BENCH',))
def test_loop_affinity_bench(device, bench, evidence):
    observe(device, bench, evidence)
