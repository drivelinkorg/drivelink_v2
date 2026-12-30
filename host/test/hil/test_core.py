"""Core, protocol, safety, and source HIL tests."""
from __future__ import annotations

import pytest

from bench import Device, Vdev, preflight, preserve_layout
from bench.watchdog import loop_attribution
import hardware_smoke
from hil._helpers import run_uart_comm_script

# (type, label) of the modules that a raw smoke saves while it runs.
CORE_MODULES = [(112, 'f3b_motor'), (113, 'f3b_encoder'), (115, 'f3b_fusion')]
SAFETY_MODULES = [(112, 'safety_mock')]


def run_smoke(bench, device, script, *args, timeout=120):
    """A raw smoke of the main firmware, told which board to expect."""
    port = device.endpoint if bench.target == 'vdev' else bench.protocol_port
    assert port is not None
    run_uart_comm_script(script, *bench.board.raw_args(port, bench.inventory.main.device_id), *args, timeout=timeout)


def run_saving_smoke(bench, device, modules, script, *args):
    """A raw smoke that saves `modules`. When it fails or is cut off, the saved layout comes back all the same."""
    info, snapshot = preflight(device, extra_refs=('0:0:3',))
    snapshot.temporary = list(modules)
    with preserve_layout(device, info, snapshot):
        run_smoke(bench, device, script, *args)


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CORE-SMOKE',), generic=True)
def test_hardware_smoke(device, bench, evidence):
    hardware_smoke.run(bench.cli_path, device.endpoint, cli=device, report=str(evidence.path('hardware_smoke.json')))


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-PROTOCOL',))
def test_smoke_protocol_firmware(bench, device):
    run_smoke(bench, device, 'smoke_protocol_firmware.py')


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-CORE-LAYOUT',), generic=True)
def test_smoke_core_firmware(bench, device):
    run_saving_smoke(bench, device, CORE_MODULES, 'smoke_core_firmware.py')


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-SAFE-MODE',))
def test_smoke_core_safe_mode(bench, device):
    run_saving_smoke(bench, device, CORE_MODULES, 'smoke_core_firmware.py', '--safe-mode')


@pytest.mark.hil(group='safety', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-SAFETY',))
def test_smoke_safety_firmware(bench, device):
    run_saving_smoke(bench, device, SAFETY_MODULES, 'smoke_safety_firmware.py')


@pytest.fixture
def faulting(request, bench):
    """A device that accepts BenchStall: the bench image, or a vdev of its own."""
    if bench.target != 'vdev':
        yield request.getfixturevalue('device')
        return
    with Vdev(bench.vdev_path, '--board', bench.board.vdev_board, '--allow-crash') as process:
        yield Device(bench.cli_path, process.endpoint)


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('vdev', 'bench'),
                 checklist=('HIL-SAFETY-BENCH',))
def test_smoke_safety_bench(bench, faulting):
    if bench.target == 'vdev':  # it ends at a crash and keeps no record (simulation/D-88)
        run_saving_smoke(bench, faulting, SAFETY_MODULES, 'smoke_safety_firmware.py', '--bench', '--no-crash')
        return
    run_saving_smoke(bench, faulting, SAFETY_MODULES, 'smoke_safety_firmware.py', '--bench',
                     *bench.board.crash_args())


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-WATCHDOG',))
def test_smoke_safety_wdt(bench, device):
    run_saving_smoke(bench, device, SAFETY_MODULES, 'smoke_safety_firmware.py', '--bench', '--wdt',
                     *bench.board.crash_args())


@pytest.mark.hil(group='safety', needs=('bare',), image='bench', targets=('bench',),
                 checklist=('HIL-LOOP-ATTRIBUTION',))
def test_loop_attribution(device, bench, evidence):
    evidence.metric('loop_attribution', loop_attribution(device, one_reset_s=bench.board.one_reset_s))


@pytest.mark.hil(group='clock', needs=('bare',), image='normal', targets=('vdev', 'bench'),
                 checklist=('HIL-SOURCES',))
def test_smoke_sources_firmware(bench, device, evidence):
    window = ()
    if bench.target == 'vdev':
        device.reboot(save=True)  # the smoke wants a saved layout, which a new vdev hasn't
        window = ('--seconds', '5')  # its loops' times are the PC's: the window only has to show the links
    # Two windows of 35 s and five reboots, each up to several seconds until a USB port is back.
    run_smoke(bench, device, 'smoke_sources_firmware.py', '--pairs', str(bench.board.source_pairs),
              '--report', str(evidence.path('smoke_sources.json')), *window, timeout=180)
