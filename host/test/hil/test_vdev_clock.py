"""vdev's clock waits for its loops (host/vdev/README.md, Desktop timing): a pause of the PC is slower time, and
an injected stall is still a stall."""
from __future__ import annotations

import time

import pytest

from bench import Device, Vdev, wait_until
from bench.scenario import send
from motor_smoke import MOCK_MOTOR_LAYOUT, add_mock_motor, loop0_overruns

ARMED, FAULT = 1, 2
LOOP_STALLED = 4
HALT_S = .3  # a 1 kHz loop may miss 8 ms
STALL_MS = 2000
WATCHDOG_MS = 1500


@pytest.fixture
def start(bench, tmp_path):
    """start(*options) runs a vdev at its factory loop rates, ready to arm with a mock motor. Returns it, its
    device and scenario(action)."""
    running = []

    def run(*options):
        control = tmp_path / 'scenario'
        process = Vdev(bench.vdev_path, '--scenario-file', control, *options).__enter__()
        running.append(process)
        cli = Device(bench.cli_path, process.endpoint)
        _, _, pid = add_mock_motor(cli, MOCK_MOTOR_LAYOUT)
        cli('set', f'0:0:4={WATCHDOG_MS}')
        cli.reboot()
        cli('cmd-config', 0, 0, f'{pid}:514')
        return process, cli, lambda action: send(control, action)

    yield run
    for process in running:
        process.__exit__()


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-VDEV-CLOCK',))
def test_halt_is_no_stall(start):
    """Neither the loops' monitor nor the command watchdog sees the PC pause an armed vdev."""
    process, cli, _ = start()
    for halt_s in (HALT_S, WATCHDOG_MS / 1000 + .5):
        cli('arm')
        before = cli('status')
        process.pause(halt_s)
        after = cli('status')
        assert before['arm_state'] == after['arm_state'] == ARMED, (halt_s, before, after)
        assert after['overruns'] == before['overruns'], (halt_s, before, after)
        cli('disarm')


@pytest.mark.hil(group='core', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-VDEV-CLOCK',))
def test_halt_disarms_on_the_pc_clock(start):
    """The same halt with --pc-clock, so the case above can fail. The loop may tick before the monitor looks:
    then it takes another halt."""
    process, cli, _ = start('--pc-clock')

    def halted():
        cli('arm')
        process.pause(HALT_S)
        status = cli('status')
        if status['arm_state'] == FAULT:
            return status
        cli('disarm')
        return None

    assert wait_until(halted, 'a halt to disarm', timeout=30)['last_disarm_reason'] == LOOP_STALLED


@pytest.mark.parametrize('stall', ('scenario', 'bench'))
@pytest.mark.hil(group='core', needs=('bare',), image='bench', targets=('vdev',), checklist=('HIL-VDEV-CLOCK',))
def test_stall_disarms(start, stall):
    """The clock doesn't wait for a loop that waits for the clock: the monitor disarms during the stall, whose
    missed periods the loop counts only when it ends."""
    _, cli, scenario = start('--allow-crash')
    rate = next(loop['rate_hz'] for loop in cli('info')['loops'] if loop['id'] == 0)
    missed = rate * STALL_MS // 1000
    cli('arm')
    before = loop0_overruns(cli('status'))
    if stall == 'scenario':
        scenario(f'loop-stall 0 {STALL_MS}')
    else:
        cli('bench-stall', 0, STALL_MS)
    frames, deadline = [], time.monotonic() + STALL_MS / 1000 + 20
    while time.monotonic() < deadline and (not frames or loop0_overruns(frames[-1]) < before + missed // 2):
        frames += cli.frames('status', 5)
    fault = next((frame for frame in frames if frame['arm_state'] == FAULT), None)
    assert fault is not None and fault['last_disarm_reason'] == LOOP_STALLED, frames[-3:]
    assert loop0_overruns(fault) < before + missed // 2 <= loop0_overruns(frames[-1]), (before, fault, frames[-1])
