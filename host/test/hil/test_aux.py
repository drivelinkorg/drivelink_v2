"""Auxiliary controller HIL tests."""
from __future__ import annotations

import pytest

import aux_bus_bench
import aux_smoke
import aux_update_smoke


@pytest.mark.hil(group='aux', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-AUX-VDEV',))
def test_aux_vdev(bench, vdev):
    aux_smoke.run(bench.cli_path, vdev.endpoint)


@pytest.mark.hil(group='aux', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-AUX-LOOP-VDEV',))
def test_aux_closed_loop_vdev(bench, vdev):
    aux_smoke.run_closed_loop(bench.cli_path, vdev.endpoint)


@pytest.mark.hil(group='aux', needs=('bare',), image='normal', targets=('vdev',), checklist=('HIL-AUX-UPDATE-VDEV',))
def test_aux_update_vdev(bench, vdev):
    aux_update_smoke.run(bench.cli_path, vdev.endpoint)


@pytest.mark.hil(
    group='buses',
    needs=('bare',),
    image='normal',
    drives=(
        'aux_sclk',
        'aux_mosi',
        'aux_miso',
        'aux_cs0',
        'aux_spi_boot0',
        'aux_sda',
        'aux_scl',
        'aux_i2c_boot0',
        'aux_servo',
    ),
    targets=('bench',),
    checklist=('HIL-AUX-BARE',),
)
def test_aux_bus_bench(device, bench, evidence, request):
    roles = request.node.get_closest_marker('hil').kwargs['drives']
    aux_bus_bench.run(
        device,
        evidence.path('aux_bus.json'),
        evidence.dir / 'aux_recovery.json',
        pins={role: bench.inventory.pin_for(role) for role in roles},
    )
