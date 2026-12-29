"""vdev's models against the bare boards."""
from __future__ import annotations

import pytest

import model_parity


@pytest.mark.hil(
    group='buses',
    needs=('bare',),
    image='normal',
    drives=('aux_sclk', 'aux_mosi', 'aux_miso', 'aux_cs0', 'aux_sda', 'aux_scl', 'enc_a', 'enc_b'),
    targets=('vdev', 'bench'),
    every_vdev=True,
    checklist=('HIL-MODEL-PARITY',),
)
def test_model_parity(device, bench, evidence, bare, request):
    """SPI clocks, a capped encoder filter and a missing IMU: the same values on vdev and on the board."""
    unplug = None
    if bench.target == 'vdev':
        scenario = request.getfixturevalue('scenario')

        def unplug(unit, address):
            scenario(f'i2c-unplug {unit} {address:#x}')  # for good: this vdev ends with the case

    expected = model_parity.expected_values(bench.board)
    measured = model_parity.measure(device, bench.board, bench.inventory.harness.roles, unplug=unplug)
    evidence.metric('expected', expected)
    evidence.metric('measured', measured)
    # vdev's records always arrive; a board's can leave before its link is up.
    unseen = [name for name in expected if expected[name] is not None and measured[name] is None]
    assert bench.target == 'bench' or not unseen, unseen
    compared = expected.keys() - unseen
    assert {name: measured[name] for name in compared} == {name: expected[name] for name in compared}
    if unseen:
        evidence.defer('the records of the boot did not reach the host, so not compared: ' + ', '.join(unseen))
