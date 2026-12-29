"""Unloaded USB CDC and pinless runtime checks on the WeAct H723."""
from argparse import Namespace
import json
import os
from pathlib import Path
import struct

import pytest

from bench import Device, Vdev, read_json, stacks, wait_until, write_json
from hil._helpers import run_uart_comm_script
from raw_connection import RawConnection, core_request
import time_smoke

SYSTEM, GROUPS = 1, 5  # command families
ARM, CMD_CONFIG = 2, 4
OK = 0
DISARMED = 0
BY_WATCHDOG = 2  # disarm reason
MOCK, MOCK_COMMAND = 112, 512
CORE_SOURCE, USB_LINK_LOST = 4, 0x108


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
