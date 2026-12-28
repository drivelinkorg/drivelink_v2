"""Unloaded USB CDC and pinless runtime checks on the WeAct H723."""
from argparse import Namespace
import json
import os
from pathlib import Path

import pytest

from bench import read_json, stacks, write_json
from hil._helpers import run_uart_comm_script
import time_smoke


@pytest.mark.hil(group='core', needs=('bare', 'usb-link'), targets=('bench',), checklist=('HIL-H723-CDC',))
def test_h723_cdc(bench, evidence):
    board = bench.inventory.main
    result = run_uart_comm_script('smoke_h723_cdc.py', '--port', board.protocol.resolve(),
                                  '--uid', board.device_id, '--samples')
    write_json(evidence.path('cdc.json'), json.loads(result.stdout))


@pytest.mark.hil(group='clock', targets=('bench',), checklist=('HIL-H723-TIME',))
@pytest.mark.parametrize('traffic', (False, True), ids=('idle', 'traffic'))
def test_h723_time(device, bench, evidence, traffic):
    summary = time_smoke.run(Namespace(cli=bench.cli_path, endpoint=device.endpoint,
                                       duration=time_smoke.BENCH_DURATION_S, traffic=traffic, warmup_only=False,
                                       jitter_us=2000, change_us=2000,
                                       report=str(evidence.path('time.json'))), cli=device)
    if traffic:
        assert summary['device_overruns'] == 0, summary
    evidence.metric('time', summary)


def check_stacks(device, evidence, image):
    fixed = {'main', 'link_rx', 'link_tx', 'diag', 'timer', 'core_cfg', 'usb_service', 'watchdog'}
    loops = {f"core_loop_{loop['id']}" for loop in device('info')['loops']}
    free = {row['name']: row['free_bytes'] for row in device('task-stats')}
    stacks.require_free(free, fixed | loops)
    path = os.environ.get('DRIVELINK_HIL_STACK_BASELINE')
    baseline = Path(path) if path else Path(__file__).with_name('stack_baseline_h723.json')
    stacks.require_baseline(free, read_json(baseline)[image])
    evidence.metric('stacks', free)
    write_json(evidence.path('tasks-and-heap.json'), {'stacks': free, 'heap': device('heap-stats')})


@pytest.mark.hil(group='core', targets=('bench',), checklist=('HIL-H723-STACK',))
def test_h723_stack(device, evidence):
    check_stacks(device, evidence, 'normal')


@pytest.mark.hil(group='core', image='bench', targets=('bench',), checklist=('HIL-H723-STACK-BENCH',))
def test_h723_stack_bench(device, evidence):
    check_stacks(device, evidence, 'bench')
