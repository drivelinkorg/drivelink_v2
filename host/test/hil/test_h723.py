"""The USB CDC link of the WeAct H723."""
import json

import pytest

from bench import write_json
from hil._helpers import run_uart_comm_script


@pytest.mark.hil(group='core', needs=('bare', 'usb-link'), targets=('bench',), checklist=('HIL-H723-CDC',))
def test_h723_cdc(bench, evidence):
    board = bench.inventory.main
    result = run_uart_comm_script('smoke_h723_cdc.py', '--port', board.protocol.resolve(),
                                  '--uid', board.device_id, '--samples')
    write_json(evidence.path('cdc.json'), json.loads(result.stdout))
