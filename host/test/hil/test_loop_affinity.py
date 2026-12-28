"""Loop placement and stack HIL tests over the firmware link."""
from __future__ import annotations

import os
from pathlib import Path

import pytest

from bench import read_json, stacks
import loop_affinity_smoke


@pytest.mark.hil(group='core', needs=('bare', 'two-cores'), image='normal', targets=('vdev',),
                 checklist=('HIL-AFFINITY',))
def test_loop_affinity(device, bench, evidence):
    loop_affinity_smoke.run(bench.cli_path, device.endpoint, cli=device,
                           report=str(evidence.path('loop_affinity.json')))


def observe(device, bench, evidence):
    """The free stack of every task with two added loops, and the loops' placement where there are two cores."""
    report = evidence.path('stacks.json')
    loop_affinity_smoke.run(bench.cli_path, device.endpoint, cli=device, check_stacks=True, stack_seconds=35,
                           bench=bench.image == 'bench', report=str(report), tasks=bench.board.fixed_tasks)
    free = read_json(report)['stacks']
    evidence.metric('stacks', free)
    path = os.environ.get('DRIVELINK_HIL_STACK_BASELINE') or Path(__file__).with_name(bench.board.stack_baseline)
    baseline = read_json(path)[bench.image]
    evidence.metric('stack_baseline_seeded', bool(baseline))
    stacks.require_baseline(free, baseline)


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('bench',),
                 checklist=('HIL-STACK-NORMAL',), generic=True)
def test_stacks(device, bench, evidence):
    observe(device, bench, evidence)


@pytest.mark.hil(group='core', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-STACK-BENCH',))
def test_stacks_bench(device, bench, evidence):
    observe(device, bench, evidence)
