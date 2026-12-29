"""The USB CDC link of the WeAct H723."""
import json
import struct

import pytest

from bench import Device, Vdev, wait_until, write_json
from hil._helpers import run_uart_comm_script
from raw_connection import RawConnection, core_request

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
